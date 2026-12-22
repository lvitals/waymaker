/*
 * cli.c -- wmkeys on the command line: what an agent runs, and the rest
 *
 *   wmkeys token [--grant-file FILE] [--json]
 *        an access token for the grant ($WMKEYS_GRANT, or the file's
 *        first line), printed: the agent's only way to the account
 *   wmkeys request --agent NAME --account ADDRESS --profile PROFILE
 *                  [--days N] [--save FILE]
 *        a grant asked for: the person allows it on the screen; printed,
 *        or saved in FILE (0600)
 *   wmkeys import-client --account ADDRESS --provider NAME [--testing] FILE
 *        the OAuth client's JSON kept, sealed
 *   wmkeys authorize --account ADDRESS --profile PROFILE
 *   wmkeys test --account ADDRESS --profile PROFILE
 *   wmkeys revoke --account ADDRESS --profile PROFILE
 *   wmkeys revoke-grant ID
 *   wmkeys list
 *        the accounts, their profiles and the grants (no secret)
 *   wmkeys providers
 *   wmkeys import-env [--env NAME] [--project NAME] [--secret PATTERN]... [--only PATTERN]...
 *                     [--file FILE]... [--choose] [--yes] [--fill] [FILE]...
 *        the values of the project's secrets, read from its files (never
 *        changed), kept in the keyring, sealed; what is said of the
 *        project kept by wmkeys ($XDG_CONFIG_HOME/wmkeys/projects)
 *        (on a terminal the files are chosen the first time, or with
 *        --choose, and what they hold is listed before it goes; the
 *        broker's window shows what is new, changed and the same)
 *   wmkeys update-env [--env NAME] [--only PATTERN]... [--yes]
 *        a project imported already, brought up to date with its files
 *   wmkeys set-secret [--env NAME] [--project NAME] [--show] NAME
 *        a value read (not shown) and kept
 *   wmkeys run [--folder DIR] [--env NAME] [--only PATTERN]... [--pass FLAG] [--] COMMAND...
 *        the command, given the variables of the project of the folder:
 *        its secrets once the person allows it on the screen, the other
 *        values its files still have; --pass FLAG puts FLAG NAME in
 *        place of {} for each (names only)
 *   wmkeys vars [--folder DIR] [--env NAME] [--names]
 *        the names of the variables the project gives, no value
 *   wmkeys backup [--keyring-only] [--parts LIST] [--project NAME]... [FILE]
 *        the keyring and the files of the keys (SSH, GnuPG, wmkeys), sealed
 *        by a passphrase the person types on the broker's window
 *        (--parts passwords,accounts,projects,ssh,gnupg,wmkeys: those
 *        alone; --project NAME: of the projects, those named)
 *   wmkeys restore [--replace] FILE
 *        a backup opened by its passphrase, typed there: the items to the
 *        keyring, the files back (those there kept, unless --replace)
 *   wmkeys import-keyring [FILE]
 *        another secrets daemon's keyring file (by default
 *        $XDG_DATA_HOME/keyrings/login.keyring), its password typed on the
 *        broker's window, what changes said there; the file never changed
 *   wmkeys send [--keyring-only] HOST:PORT, wmkeys receive [--port N]
 *        a backup from one computer to another, sealed by the passphrase
 *        typed on the one and opened by the same typed on the other
 *   wmkeys proxy --secret NAME --to URL --url-variable VAR [--header H] -- CMD
 *        the command given an address of this computer, not the secret:
 *        the broker puts it in each request it sends there, to URL only
 *
 * The exit status is 0 when it worked, 1 when it failed (why on the
 * standard error), 2 for arguments it does not know.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#define __BSD_VISIBLE 1	/* SOCK_CLOEXEC, IFF_UP: the BSDs hide them from POSIX programs */
#include "gui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define MAX_GRANT 512

static const char *option(int argc, char **argv, const char *name)
{
	int i;

	for (i = 2; i < argc - 1; i++)
		if (strcmp(argv[i], name) == 0)
			return argv[i + 1];
	return NULL;
}

static Bool flag(int argc, char **argv, const char *name)
{
	int i;

	for (i = 2; i < argc; i++)
		if (strcmp(argv[i], name) == 0)
			return True;
	return False;
}

/* the last argument that is neither an option nor an option's value */
static const char *operand(int argc, char **argv)
{
	const char *found = NULL;
	int i;

	for (i = 2; i < argc; i++) {
		if (strncmp(argv[i], "--", 2) == 0) {
			if (strcmp(argv[i], "--testing") != 0 && strcmp(argv[i], "--json") != 0 &&
			    strcmp(argv[i], "--keyring-only") != 0 && strcmp(argv[i], "--replace") != 0)
				i++;
			continue;
		}
		found = argv[i];
	}
	return found;
}

static void wipeText(char *s)
{
	if (s) {
		volatile char *p = s;

		while (*p)
			*p++ = 0;
	}
}

/* the request asked, its answer (new) or NULL, why said */
static WMPropList *ask(WMPropList *request)
{
	char *why = NULL;
	WMPropList *answer = proto_ask(request, &why);

	WMReleasePropList(request);
	if (answer == NULL) {
		fprintf(stderr, "wmkeys: %s\n", why ? why : _("It failed"));
		wfree(why);
	}
	return answer;
}

static int token(int argc, char **argv)
{
	const char *file = option(argc, argv, "--grant-file"), *env = getenv("WMKEYS_GRANT");
	char grant[MAX_GRANT] = "";
	WMPropList *answer;

	if (file) {
		FILE *f = fopen(file, "r");

		if (f == NULL || fgets(grant, sizeof(grant), f) == NULL) {
			fprintf(stderr, "wmkeys: %s: %s\n", file, _("the grant can not be read"));
			if (f)
				fclose(f);
			return 1;
		}
		fclose(f);
		grant[strcspn(grant, "\r\n")] = 0;
	} else if (env && strlen(env) < sizeof(grant)) {
		strcpy(grant, env);
	} else {
		fprintf(stderr, "wmkeys: %s\n", _("no grant: set WMKEYS_GRANT, or give --grant-file FILE"));
		return 2;
	}
	answer = ask(pl_dict("Op", "Token", "Grant", grant, NULL));
	wipeText(grant);
	if (answer == NULL)
		return 1;
	if (flag(argc, argv, "--json"))
		printf("{\"access_token\":\"%s\",\"token_type\":\"Bearer\",\"expires_in\":%s,\"scope\":\"%s\","
		       "\"account\":\"%s\",\"profile\":\"%s\"}\n", pl_get_str(answer, "Token"), pl_get_str(answer, "ExpiresIn"),
		       pl_get_str(answer, "Scopes"), pl_get_str(answer, "Account"), pl_get_str(answer, "Profile"));
	else
		printf("%s\n", pl_get_str(answer, "Token"));
	WMReleasePropList(answer);
	return 0;
}

static int request(int argc, char **argv)
{
	const char *agent = option(argc, argv, "--agent"), *account = option(argc, argv, "--account");
	const char *profile = option(argc, argv, "--profile"), *days = option(argc, argv, "--days");
	const char *save = option(argc, argv, "--save");
	WMPropList *answer;
	char *grant;
	int status = 0;

	if (agent == NULL || account == NULL || profile == NULL)
		return 2;
	answer = ask(pl_dict("Op", "RequestGrant", "Agent", agent, "Account", account, "Profile", profile, "Days",
			     days ? days : "30", NULL));
	if (answer == NULL)
		return 1;
	grant = wstrdup(pl_get_str(answer, "Grant"));
	if (save) {
		char *line = wstrprintf("%s\n", grant);

		if (!gui_write_private(save, line)) {
			fprintf(stderr, "wmkeys: %s: %s\n", save, _("could not be written"));
			status = 1;
		}
		wipeText(line);
		wfree(line);
	} else {
		printf("%s\n", grant);
	}
	wipeText(grant);
	wfree(grant);
	WMReleasePropList(answer);
	return status;
}

static int importClient(int argc, char **argv)
{
	const char *account = option(argc, argv, "--account"), *provider = option(argc, argv, "--provider");
	const char *file = operand(argc, argv);
	WMPropList *answer;
	char *json;

	if (account == NULL || provider == NULL || file == NULL)
		return 2;
	if ((json = gui_read_file(file, 256u << 10)) == NULL) {
		fprintf(stderr, "wmkeys: %s: %s\n", file, _("can not be read"));
		return 1;
	}
	answer = ask(pl_dict("Op", "ImportClient", "Account", account, "Provider", provider, "Json", json, "Testing",
			     flag(argc, argv, "--testing") ? "yes" : "no", NULL));
	wipeText(json);
	wfree(json);
	if (answer == NULL)
		return 1;
	printf(_("kept: you may delete %s now\n"), file);
	WMReleasePropList(answer);
	return 0;
}

/* Authorize, Test, Revoke: an account and a profile */
static int accountOp(int argc, char **argv, const char *op)
{
	const char *account = option(argc, argv, "--account"), *profile = option(argc, argv, "--profile");
	WMPropList *answer;

	if (account == NULL || profile == NULL)
		return 2;
	if (strcmp(op, "Authorize") == 0)
		fprintf(stderr, _("wmkeys: the browser opens: sign in as %s and allow it\n"), account);
	answer = ask(pl_dict("Op", op, "Account", account, "Profile", profile, NULL));
	if (answer == NULL)
		return 1;
	printf("%s\n", _("done"));
	WMReleasePropList(answer);
	return 0;
}

static int providers(void)
{
	WMPropList *answer = ask(pl_dict("Op", "Providers", NULL)), *all, *keys;
	int i, j;

	if (answer == NULL)
		return 1;
	all = pl_get(answer, "Providers");
	keys = all ? WMGetPLDictionaryKeys(all) : NULL;
	for (i = 0; keys && i < WMGetPropListItemCount(keys); i++) {
		const char *name = WMGetFromPLString(WMGetFromPLArray(keys, i));
		WMPropList *profiles = pl_get(pl_get(all, name), "Profiles");
		WMPropList *pk = profiles ? WMGetPLDictionaryKeys(profiles) : NULL;

		printf("%s\n", name);
		for (j = 0; pk && j < WMGetPropListItemCount(pk); j++) {
			const char *p = WMGetFromPLString(WMGetFromPLArray(pk, j));
			const char *d = pl_get_str(pl_get(profiles, p), "Description");

			printf("    %-16s %s\n", p, d ? _(d) : "");
		}
		if (pk)
			WMReleasePropList(pk);
	}
	if (keys)
		WMReleasePropList(keys);
	WMReleasePropList(answer);
	return 0;
}

/* --- what the keyring has: asked on the bus, the loop run until it answers ------------------- */

static struct {
	Bool done;
	WMArray *items;
	char *why;
} awaited;

static void found(WMArray *items, const char *why, void *data)
{
	(void)data;
	awaited.items = items;
	awaited.why = why ? wstrdup(why) : NULL;
	awaited.done = True;
}

static void deleted(const char *why, void *data)
{
	(void)data;
	awaited.why = why ? wstrdup(why) : NULL;
	awaited.done = True;
}

static void run(void)
{
	while (!awaited.done)
		WHandleEvents(-1);
	awaited.done = False;
}

static WMArray *search(WMPropList *attrs)
{
	WMSecretsSearch(attrs, found, NULL);
	WMReleasePropList(attrs);
	run();
	if (awaited.items == NULL) {
		fprintf(stderr, "wmkeys: %s\n", awaited.why ? awaited.why : _("It failed"));
		wfree(awaited.why);
		awaited.why = NULL;
	}
	return awaited.items;
}

static const char *at(WMSecretItem *it, const char *key)
{
	const char *v = pl_get_str(it->attributes, key);

	return v ? v : "";
}

static int list(void)
{
	static const char *const kinds[] = { KIND_CLIENT, KIND_TOKEN, KIND_GRANT };
	int k, i;

	for (k = 0; k < 3; k++) {
		WMArray *items = search(pl_dict(WMSecretSealedAttribute, "yes", KIND_ATTRIBUTE, kinds[k], NULL));

		if (items == NULL)
			return 1;
		for (i = 0; i < (int)WMGetArrayItemCount(items); i++) {
			WMSecretItem *it = WMGetFromArray(items, i);

			if (k == 0) {
				printf("account   %s  %s%s\n", at(it, ACCOUNT_ATTRIBUTE), at(it, PROVIDER_ATTRIBUTE),
				       strcmp(at(it, TESTING_ATTRIBUTE), "yes") == 0 ? _("  (test mode)") : "");
			} else if (k == 1) {
				printf("profile   %s  %s\n", at(it, ACCOUNT_ATTRIBUTE), at(it, PROFILE_ATTRIBUTE));
			} else {
				const char *exp = at(it, EXPIRES_ATTRIBUTE);
				char until[32] = "never";

				if (strcmp(exp, "never") != 0 && *exp) {
					time_t t = (time_t)atol(exp);
					struct tm tm;

					localtime_r(&t, &tm);
					strftime(until, sizeof(until), "%Y-%m-%d", &tm);
				}
				printf("grant     %s  agent=%s  %s  %s  until %s\n", at(it, GRANT_ATTRIBUTE), at(it, AGENT_ATTRIBUTE),
				       at(it, ACCOUNT_ATTRIBUTE), at(it, PROFILE_ATTRIBUTE), until);
			}
		}
		WMFreeArray(items);
	}
	return 0;
}

static int revokeGrant(const char *id)
{
	WMArray *items;
	int i, status = 0;

	if (id == NULL)
		return 2;
	items = search(pl_dict(KIND_ATTRIBUTE, KIND_GRANT, GRANT_ATTRIBUTE, id, NULL));
	if (items == NULL)
		return 1;
	if (WMGetArrayItemCount(items) == 0) {
		fprintf(stderr, "wmkeys: %s: %s\n", id, _("no such grant"));
		status = 1;
	}
	for (i = 0; i < (int)WMGetArrayItemCount(items); i++) {
		WMSecretsDelete(((WMSecretItem *)WMGetFromArray(items, i))->path, deleted, NULL);
		run();
		if (awaited.why) {
			fprintf(stderr, "wmkeys: %s\n", awaited.why);
			wfree(awaited.why);
			awaited.why = NULL;
			status = 1;
		}
	}
	WMFreeArray(items);
	return status;
}

/* --- a project's variables ------------------------------------------------------------------ */

/* the options of import-env, set-secret and run */
typedef struct {
	const char *env, *project;
	WMArray *secrets;	/* --secret PATTERN, each */
	WMArray *files;	/* --file FILE, each (and import-env's operands) */
	const char *name;	/* set-secret's NAME */
	const char *to, *header, *variable;	/* proxy's --to, --header, --url-variable */
	WMArray *only;	/* run: --only PATTERN, each; none: every variable */
	const char *pass;	/* run: --pass FLAG, put before each name in place of {} */
	const char *folder;	/* --folder DIR: the project found from there, not from here */
	Bool show;	/* set-secret: --show, the value seen as it is typed (an address, no secret) */
	Bool yes, choose;	/* import-env: --yes (no question), --choose (the files chosen again) */
	Bool fill;	/* import-env: --fill, the secrets with no value in the files asked for (an example file) */
	int command;	/* run: where the command begins */
} ProjectArgs;

/* False: what is not understood (the usage said) */
static Bool projectArgs(int argc, char **argv, ProjectArgs *a, Bool command)
{
	int i;

	memset(a, 0, sizeof(*a));
	a->secrets = WMCreateArray(4);
	a->files = WMCreateArray(4);
	a->only = WMCreateArray(4);
	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--") == 0 && command) {
			a->command = i + 1;
			break;
		} else if (strcmp(argv[i], "--env") == 0 && i + 1 < argc) {
			a->env = argv[++i];
		} else if (strcmp(argv[i], "--project") == 0 && i + 1 < argc) {
			a->project = argv[++i];
		} else if (strcmp(argv[i], "--secret") == 0 && i + 1 < argc) {
			WMAddToArray(a->secrets, argv[++i]);
		} else if (strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
			WMAddToArray(a->files, argv[++i]);
		} else if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) {
			a->to = argv[++i];
		} else if (strcmp(argv[i], "--header") == 0 && i + 1 < argc) {
			a->header = argv[++i];
		} else if (strcmp(argv[i], "--url-variable") == 0 && i + 1 < argc) {
			a->variable = argv[++i];
		} else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc) {
			WMAddToArray(a->only, argv[++i]);
		} else if (strcmp(argv[i], "--pass") == 0 && i + 1 < argc) {
			a->pass = argv[++i];
		} else if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc) {
			a->folder = argv[++i];
		} else if (strcmp(argv[i], "--show") == 0 && !command) {
			a->show = True;
		} else if (strcmp(argv[i], "--yes") == 0 && !command) {
			a->yes = True;
		} else if (strcmp(argv[i], "--choose") == 0 && !command) {
			a->choose = True;
		} else if (strcmp(argv[i], "--fill") == 0 && !command) {
			a->fill = True;
		} else if (strcmp(argv[i], "--names") == 0 && !command) {
			/* vars: its own flag */
		} else if (strncmp(argv[i], "--", 2) == 0) {
			return False;
		} else if (command) {
			a->command = i;
			break;
		} else {
			WMAddToArray(a->files, argv[i]);
		}
	}
	return !command || (a->command > 0 && a->command < argc);
}

static void freeProjectArgs(ProjectArgs *a)
{
	WMFreeArray(a->secrets);
	WMFreeArray(a->files);
	WMFreeArray(a->only);
}

/* the project of the folder, changed by the options given */
static Project *projectOf(ProjectArgs *a)
{
	Project *p = project_find(a->folder ? a->folder : ".", a->env);
	int i;

	if (a->project)
		project_set_name(p, a->project);
	if (WMGetArrayItemCount(a->files)) {
		WMPropList *files = WMCreatePLArray(NULL);

		for (i = 0; i < (int)WMGetArrayItemCount(a->files); i++) {
			char *name = project_file_name(p, WMGetFromArray(a->files, i));
			WMPropList *s = pl_str(name);

			WMAddToPLArray(files, s);
			WMReleasePropList(s);
			wfree(name);
		}
		project_set_files(p, files);
		WMReleasePropList(files);
	}
	for (i = 0; i < (int)WMGetArrayItemCount(a->secrets); i++)
		project_add_secret(p, WMGetFromArray(a->secrets, i));
	return p;
}

/* the values of names kept in the keyring, the person allowing it on the screen; True when kept */
/* the values of names kept in the keyring, the person allowing it on the screen: the broker's answer
 * (new; Made, Changed, Same, Absent), NULL when not kept (said) */
static WMPropList *keptSecrets(const char *project, WMPropList *secrets)
{
	WMPropList *request = pl_dict("Op", "PutSecrets", "Project", project, NULL);

	pl_put(request, "Secrets", WMRetainPropList(secrets));
	return ask(request);
}

static Bool keepSecrets(const char *project, WMPropList *secrets)
{
	WMPropList *answer = keptSecrets(project, secrets);

	if (answer == NULL)
		return False;
	WMReleasePropList(answer);
	return True;
}

static void wipeSecrets(WMPropList *secrets)
{
	WMPropList *keys = WMGetPLDictionaryKeys(secrets);
	int i;

	for (i = 0; i < WMGetPropListItemCount(keys); i++)
		wipeText(WMGetFromPLString(WMGetFromPLDictionary(secrets, WMGetFromPLArray(keys, i))));
	WMReleasePropList(keys);
}

/* import-env [--env NAME] [--project NAME] [--secret PATTERN]... [--file FILE]... [FILE]...:
 * the values of the project's secrets, read from its files, kept in the keyring; the files are
 * not changed; what is said of the project (its files, its secrets) is kept by wmkeys */
static Bool wanted(ProjectArgs *a, const char *name);

/* the dictionary left with the variables --only names (all of them when it names none) */
static void onlyWanted(ProjectArgs *a, WMPropList *values)
{
	WMPropList *keys = WMGetPLDictionaryKeys(values);
	int i;

	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		WMPropList *k = WMGetFromPLArray(keys, i);

		if (!wanted(a, WMGetFromPLString(k))) {
			wipeText(WMGetFromPLString(WMGetFromPLDictionary(values, k)));
			WMRemoveFromPLDictionary(values, k);
		}
	}
	WMReleasePropList(keys);
}

/* a line read from the terminal (new; "" at its end) */
static char *readLine(void)
{
	char buf[1024];

	if (fgets(buf, sizeof(buf), stdin) == NULL)
		buf[0] = 0;
	buf[strcspn(buf, "\r\n")] = 0;
	return wstrdup(buf);
}

/* yes, unless the person says no (n, N, não...) */
static Bool askYes(const char *question)
{
	char *answer;
	Bool yes;

	printf("%s ", question);
	fflush(stdout);
	answer = readLine();
	yes = *answer == 0 || strchr("sSyY", *answer) != NULL;
	wfree(answer);
	return yes;
}

/* the files of the project chosen among those of its folder: their numbers, Enter keeping those it has */
static Bool chooseFiles(Project *p)
{
	WMArray *found = project_env_files(project_root(p));
	WMPropList *now = project_files(p), *chosen;
	char *answer, *at, *end;
	int i;
	Bool ok = True;

	if (WMGetArrayItemCount(found) == 0) {
		fprintf(stderr, _("wmkeys: %s has no file of variables (.env, .env.*): give one with --file\n"), project_root(p));
		WMFreeArray(found);
		WMReleasePropList(now);
		return False;
	}
	printf(_("Files of variables in %s:\n"), project_root(p));
	for (i = 0; i < (int)WMGetArrayItemCount(found); i++) {
		const char *f = WMGetFromArray(found, i);
		Bool in = False;
		int j;

		for (j = 0; j < WMGetPropListItemCount(now); j++)
			in |= strcmp(WMGetFromPLString(WMGetFromPLArray(now, j)), f) == 0;
		printf("  %d) %s%s\n", i + 1, f, in ? _("  (chosen)") : "");
	}
	printf("%s", _("Which to import? Their numbers, apart (a later file's value wins); Enter: those chosen. "));
	fflush(stdout);
	answer = readLine();
	if (*answer) {
		chosen = WMCreatePLArray(NULL);
		for (at = answer; *at; at = end) {
			long n = strtol(at, &end, 10);

			if (end == at) {
				end = at + 1;
				continue;
			}
			if (n < 1 || n > (long)WMGetArrayItemCount(found)) {
				fprintf(stderr, _("wmkeys: %ld is not one of the numbers\n"), n);
				ok = False;
				break;
			}
			{
				WMPropList *f = pl_str(WMGetFromArray(found, (int)n - 1));

				WMAddToPLArray(chosen, f);
				WMReleasePropList(f);
			}
		}
		if (ok && WMGetPropListItemCount(chosen) > 0)
			project_set_files(p, chosen);
		WMReleasePropList(chosen);
	}
	wfree(answer);
	WMFreeArray(found);
	WMReleasePropList(now);
	return ok;
}

/* a list of names written under its heading, when it has any */
static void saidNames(const char *heading, WMPropList *names)
{
	int i;

	if (names == NULL || !WMIsPLArray(names) || WMGetPropListItemCount(names) == 0)
		return;
	printf("%s (%d):", heading, WMGetPropListItemCount(names));
	for (i = 0; i < WMGetPropListItemCount(names); i++)
		printf(" %s", WMGetFromPLString(WMGetFromPLArray(names, i)));
	printf("\n");
}

static void saidKeys(const char *heading, WMPropList *values)
{
	WMPropList *keys = WMGetPLDictionaryKeys(values);

	saidNames(heading, keys);
	WMReleasePropList(keys);
}

static char *readValue(const char *name, Bool show);

/* import-env [--env NAME] [--project NAME] [--secret PATTERN]... [--only PATTERN]... [--file FILE]...
 * [--choose] [--yes] [FILE]...; update-env the same for a project imported already, with its files.
 * The files are chosen (on a terminal, the first time or with --choose), what they have is shown, the
 * person says yes, and the broker shows on the screen what changes before keeping it. */
static int importEnv(int argc, char **argv, Bool update)
{
	ProjectArgs a;
	Project *p;
	WMPropList *files, *all, *plain, *answer, *before = NULL;
	char *why = NULL, *name;
	int i, status = 0, read = 0;
	Bool tty = isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);

	if (!projectArgs(argc, argv, &a, False)) {
		freeProjectArgs(&a);
		return 2;
	}
	p = projectOf(&a);
	{
		/* the project's files as kept, before those given here */
		Project *kept = project_find(a.folder ? a.folder : ".", a.env);

		before = project_files(kept);
		project_free(kept);
	}
	if (update && !project_known(p)) {
		fprintf(stderr, _("wmkeys: %s is in no project imported yet: wmkeys import-env\n"), project_root(p));
		WMReleasePropList(before);
		project_free(p);
		freeProjectArgs(&a);
		return 1;
	}
	/* the files: those given, or chosen on a terminal (the first time, or --choose) */
	if (tty && !a.yes && WMGetArrayItemCount(a.files) == 0 && (a.choose || (!update && !project_known(p))) &&
	    !chooseFiles(p)) {
		WMReleasePropList(before);
		project_free(p);
		freeProjectArgs(&a);
		return 1;
	}
	name = project_name(p);
	files = project_files(p);
	all = WMCreatePLDictionary(NULL, NULL);
	plain = WMCreatePLDictionary(NULL, NULL);
	printf(_("Project \"%s\" (%s)\n"), name, project_root(p));
	/* in order: a later file's value is the one the readers keep */
	for (i = 0; i < WMGetPropListItemCount(files); i++) {
		const char *file = WMGetFromPLString(WMGetFromPLArray(files, i));
		char *path = project_file_path(p, file);
		EnvFile *f = env_read(path, &why);

		if (f == NULL) {
			fprintf(stderr, "wmkeys: %s\n", why);
			wfree(why);
			why = NULL;
		} else {
			WMPropList *s = env_secrets(f, p), *o = env_plain(f, p);

			onlyWanted(&a, s);
			onlyWanted(&a, o);
			/* --fill: those it names with no value (an example file's), asked for; Enter leaves one out */
			if (a.fill) {
				int j;

				for (j = 0; j < env_count(f); j++) {
					const char *var = env_name(f, j);

					if (*env_value(f, j) || !project_is_secret(p, var) || !wanted(&a, var) || pl_get(all, var) ||
					    pl_get(s, var))
						continue;
					{
						char *value = readValue(var, False);

						if (*value)
							pl_put_str(s, var, value);
						memset(value, 0, strlen(value));
						wfree(value);
					}
				}
			}
			printf(_("  %s: %d secrets, %d other values\n"), file, WMGetPropListItemCount(s), WMGetPropListItemCount(o));
			/* their values now the merged ones': wiped with them */
			WMMergePLDictionaries(all, s, False);
			WMMergePLDictionaries(plain, o, False);
			WMReleasePropList(s);
			WMReleasePropList(o);
			env_free(f);
			read++;
		}
		wfree(path);
	}
	if (read == 0) {
		status = 1;
		goto out;
	}
	if (WMGetPropListItemCount(all) == 0) {
		printf(_("Project \"%s\": no secret with a value in its files\n"), name);
		goto out;
	}
	/* what goes, by name, before it goes */
	saidKeys(_("To keep in the keyring"), all);
	saidKeys(_("Not secrets (left to the files)"), plain);
	if (tty && !a.yes && !askYes(_("Go on? The broker's window then shows what changes. [Y/n]"))) {
		printf("%s", _("Nothing was kept.\n"));
		goto out;
	}
	if ((answer = keptSecrets(name, all)) == NULL) {
		status = 1;
		goto out;
	}
	/* --fill: an example file, not the project's files for later updates */
	if (a.fill)
		project_set_files(p, before);
	if (!project_save(p, &why)) {
		fprintf(stderr, "wmkeys: %s\n", why);
		wfree(why);
		status = 1;
	}
	saidNames(_("New"), pl_get(answer, "Made"));
	saidNames(_("Updated"), pl_get(answer, "Changed"));
	saidNames(_("Already the same"), pl_get(answer, "Same"));
	saidNames(_("In the keyring, not in the files (left as they are)"), pl_get(answer, "Absent"));
	WMReleasePropList(answer);
	printf("%s", _("The project's files were not changed: their values can be taken out of them, "
		       "\"wmkeys run -- COMMAND\" gives them to the command.\n"));
out:
	if (before)
		WMReleasePropList(before);
	wipeSecrets(all);
	WMReleasePropList(all);
	wipeSecrets(plain);
	WMReleasePropList(plain);
	WMReleasePropList(files);
	wfree(name);
	project_free(p);
	freeProjectArgs(&a);
	return status;
}

/* a line read from the terminal without showing it, or from what is piped (new) */
static char *readValue(const char *name, Bool show)
{
	char buf[16384];
	struct termios old, quiet;
	Bool tty = isatty(STDIN_FILENO);
	char *value;

	if (tty) {
		if (show) {
			fprintf(stderr, _("Value of %s (Enter to end): "), name);
		} else {
			/* nothing is shown as it is typed, not even dots: said, or it seems stuck */
			fprintf(stderr, _("Value of %s (not shown as you type; paste or type it, then Enter): "), name);
		}
		fflush(stderr);
		tcgetattr(STDIN_FILENO, &old);
		quiet = old;
		if (!show)
			quiet.c_lflag &= ~(tcflag_t)ECHO;
		tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
	}
	if (fgets(buf, sizeof(buf), stdin) == NULL)
		buf[0] = 0;
	if (tty) {
		tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
		if (!show)
			fputc('\n', stderr);
	}
	buf[strcspn(buf, "\r\n")] = 0;
	value = wstrdup(buf);
	wipeText(buf);
	return value;
}

/* set-secret [--env NAME] [--project NAME] NAME: its value read (not shown) and kept */
static int setSecret(int argc, char **argv)
{
	ProjectArgs a;
	Project *p;
	WMPropList *secrets;
	char *why = NULL, *name, *value;
	int status = 0;

	if (!projectArgs(argc, argv, &a, False) || WMGetArrayItemCount(a.files) != 1) {
		freeProjectArgs(&a);
		return 2;
	}
	a.name = WMGetFromArray(a.files, 0);
	WMEmptyArray(a.files);
	p = projectOf(&a);
	project_keep_secret(p, a.name);
	name = project_name(p);
	value = readValue(a.name, a.show);
	if (*value == 0) {
		fprintf(stderr, "wmkeys: %s\n", _("no value given: nothing kept"));
		wfree(value);
		wfree(name);
		project_free(p);
		freeProjectArgs(&a);
		return 1;
	}
	secrets = pl_dict(a.name, value, NULL);
	wipeText(value);
	wfree(value);
	if (!keepSecrets(name, secrets)) {
		status = 1;
	} else if (!project_save(p, &why)) {
		fprintf(stderr, "wmkeys: %s\n", why);
		wfree(why);
		status = 1;
	} else {
		printf(_("%s kept in the keyring, project \"%s\" (%s)\n"), a.name, name, project_root(p));
	}
	wipeSecrets(secrets);
	WMReleasePropList(secrets);
	wfree(name);
	project_free(p);
	freeProjectArgs(&a);
	return status;
}

/* a variable asked for: one of --only's patterns, or any when none is given */
static Bool wanted(ProjectArgs *a, const char *name)
{
	int i;

	if (WMGetArrayItemCount(a->only) == 0)
		return True;
	for (i = 0; i < (int)WMGetArrayItemCount(a->only); i++)
		if (fnmatch(WMGetFromArray(a->only, i), name, 0) == 0)
			return True;
	return False;
}

/* the values of the project's files that are not secrets, those its files still have (name -> value,
 * new); the files read only, a file not there passed over */
static WMPropList *plainValues(Project *p)
{
	WMPropList *files = project_files(p), *out = WMCreatePLDictionary(NULL, NULL);
	int i;

	for (i = 0; i < WMGetPropListItemCount(files); i++) {
		char *path = project_file_path(p, WMGetFromPLString(WMGetFromPLArray(files, i))), *why = NULL;
		EnvFile *f = access(path, R_OK) == 0 ? env_read(path, &why) : NULL;

		if (f) {
			WMPropList *plain = env_plain(f, p);

			WMMergePLDictionaries(out, plain, False);
			WMReleasePropList(plain);
			env_free(f);
		}
		wfree(why);
		wfree(path);
	}
	WMReleasePropList(files);
	return out;
}

static int byText(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* the names of a dictionary's keys a wants, sorted (an array of strings, new) */
static WMPropList *wantedNames(ProjectArgs *a, WMPropList *names)
{
	WMPropList *out = WMCreatePLArray(NULL);
	int i;

	for (i = 0; names && i < WMGetPropListItemCount(names); i++) {
		WMPropList *n = WMGetFromPLArray(names, i);

		if (WMIsPLString(n) && wanted(a, WMGetFromPLString(n)))
			WMAddToPLArray(out, n);
	}
	return out;
}

/* the command's arguments, each {} given way to FLAG NAME for each name (NULL ended, new; the
 * strings borrowed); NULL: --pass with no {} */
static char **passed(char **command, int count, const char *flag, WMArray *names)
{
	int i, j, at = 0, n = (int)WMGetArrayItemCount(names), holes = 0;
	char **out;

	for (i = 0; i < count; i++)
		if (strcmp(command[i], "{}") == 0)
			holes++;
	if (flag && holes == 0)
		return NULL;
	out = wmalloc(sizeof(char *) * (size_t)(count + holes * 2 * n + 1));
	for (i = 0; i < count; i++) {
		if (flag && strcmp(command[i], "{}") == 0) {
			for (j = 0; j < n; j++) {
				out[at++] = (char *)flag;
				out[at++] = WMGetFromArray(names, j);
			}
		} else {
			out[at++] = command[i];
		}
	}
	out[at] = NULL;
	return out;
}

/* the projects a command run here gets: the one of the folder (or --project); or, when the folder is
 * in no project wmkeys knows, every project it knows under it, in the order of their folders */
static WMArray *projectsOf(ProjectArgs *a)
{
	WMArray *out = WMCreateArrayWithDestructor(4, (void (*)(void *))project_free);
	Project *p = projectOf(a);
	WMPropList *under;
	int i;

	if (a->project || project_known(p)) {
		WMAddToArray(out, p);
		return out;
	}
	under = project_under(a->folder ? a->folder : ".");
	if (WMGetPropListItemCount(under) == 0) {
		WMAddToArray(out, p);
	} else {
		project_free(p);
		for (i = 0; i < WMGetPropListItemCount(under); i++)
			WMAddToArray(out, project_find(WMGetFromPLString(WMGetFromPLArray(under, i)), a->env));
	}
	WMReleasePropList(under);
	return out;
}

/* a variable given already by another project: said, and the first kept */
static Bool givenBefore(WMPropList *seen, const char *var, const char *project)
{
	const char *by = pl_get_str(seen, var);

	if (by == NULL)
		return False;
	if (strcmp(by, project) != 0)
		fprintf(stderr, _("wmkeys: %s is in the projects \"%s\" and \"%s\": the one of \"%s\" is given\n"), var, by,
			project, by);
	return True;
}

/* run [--folder DIR] [--env NAME] [--only PATTERN]... [--pass FLAG] [--] COMMAND...: the command
 * given the variables of the project of the folder (of the projects under it, when it is none): their
 * secrets, once the person allows it on the screen, and the other values their files still have;
 * --pass puts FLAG NAME in place of {} for each (names only: run --pass -e -- podman run {} image) */
static int runCommand(int argc, char **argv)
{
	ProjectArgs a;
	WMArray *projects, *given = WMCreateArrayWithDestructor(16, wfree);
	WMPropList *seen = WMCreatePLDictionary(NULL, NULL);
	char **args, *first = NULL;
	int i, j, at, status = 0;

	if (!projectArgs(argc, argv, &a, True)) {
		freeProjectArgs(&a);
		WMFreeArray(given);
		WMReleasePropList(seen);
		return 2;
	}
	at = a.command;
	projects = projectsOf(&a);
	for (j = 0; j < (int)WMGetArrayItemCount(projects) && status == 0; j++) {
		Project *p = WMGetFromArray(projects, j);
		char *name = project_name(p);
		WMPropList *plain = plainValues(p), *answer, *names, *mine, *secrets = NULL, *keys;

		if (first == NULL)
			first = wstrdup(name);
		/* the secrets: their names first (no value), those wanted and not given yet then asked for */
		answer = ask(pl_dict("Op", "SecretNames", "Project", name, NULL));
		names = wantedNames(&a, answer ? pl_get(answer, "Names") : NULL);
		if (answer)
			WMReleasePropList(answer);
		answer = NULL;
		mine = WMCreatePLArray(NULL);
		for (i = 0; i < WMGetPropListItemCount(names); i++)
			if (!givenBefore(seen, WMGetFromPLString(WMGetFromPLArray(names, i)), name))
				WMAddToPLArray(mine, WMGetFromPLArray(names, i));
		if (WMGetPropListItemCount(mine) > 0) {
			WMPropList *request = pl_dict("Op", "RunSecrets", "Project", name, NULL);

			pl_put(request, "Names", WMRetainPropList(mine));
			if ((answer = ask(request)) == NULL)
				status = 1;
			else
				secrets = pl_get(answer, "Secrets");
		}
		keys = secrets ? WMGetPLDictionaryKeys(secrets) : NULL;
		for (i = 0; keys && i < WMGetPropListItemCount(keys); i++) {
			const char *n = WMGetFromPLString(WMGetFromPLArray(keys, i));

			setenv(n, pl_get_str(secrets, n), 1);
			pl_put_str(seen, n, name);
			WMAddToArray(given, wstrdup(n));
		}
		if (keys)
			WMReleasePropList(keys);
		/* the other values: those of the environment stay as they are */
		keys = WMGetPLDictionaryKeys(plain);
		for (i = 0; status == 0 && i < WMGetPropListItemCount(keys); i++) {
			const char *n = WMGetFromPLString(WMGetFromPLArray(keys, i));

			if (!wanted(&a, n) || givenBefore(seen, n, name))
				continue;
			if (getenv(n) == NULL)
				setenv(n, pl_get_str(plain, n), 1);
			pl_put_str(seen, n, name);
			WMAddToArray(given, wstrdup(n));
		}
		WMReleasePropList(keys);
		if (secrets)
			wipeSecrets(secrets);
		if (answer)
			WMReleasePropList(answer);
		wipeSecrets(plain);
		WMReleasePropList(plain);
		WMReleasePropList(names);
		WMReleasePropList(mine);
		wfree(name);
	}
	WMFreeArray(projects);
	WMReleasePropList(seen);
	if (status == 0 && WMGetArrayItemCount(given) == 0) {
		fprintf(stderr, _("wmkeys: the project \"%s\" has no variable to give (wmkeys import-env; wmkeys vars)\n"),
			first ? first : "?");
		status = 1;
	}
	wfree(first);
	if (status != 0) {
		freeProjectArgs(&a);
		WMFreeArray(given);
		return status;
	}
	WMSortArray(given, byText);
	args = passed(argv + at, argc - at, a.pass, given);
	freeProjectArgs(&a);
	if (args == NULL) {
		fprintf(stderr, "wmkeys: %s\n", _("--pass needs {} in the command, where the names go"));
		WMFreeArray(given);
		return 1;
	}
	core_limit_restore();
	execvp(args[0], args);
	fprintf(stderr, "wmkeys: %s: %s\n", args[0], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}

/* vars [--folder DIR] [--env NAME] [--names]: the variables the project of the folder (the projects
 * under it, when it is none) gives a command, by name (no value): the secrets of the keyring, the
 * other values of their files */
static int listVars(int argc, char **argv)
{
	ProjectArgs a;
	Bool namesOnly = flag(argc, argv, "--names");
	WMArray *projects;
	WMPropList *seen = WMCreatePLDictionary(NULL, NULL);
	int i, j;

	if (!projectArgs(argc, argv, &a, False)) {
		freeProjectArgs(&a);
		WMReleasePropList(seen);
		return 2;
	}
	projects = projectsOf(&a);
	for (j = 0; j < (int)WMGetArrayItemCount(projects); j++) {
		Project *p = WMGetFromArray(projects, j);
		char *name = project_name(p);
		WMPropList *plain = plainValues(p), *answer, *names, *keys;
		Bool any = False;

		answer = ask(pl_dict("Op", "SecretNames", "Project", name, NULL));
		names = wantedNames(&a, answer ? pl_get(answer, "Names") : NULL);
		keys = WMGetPLDictionaryKeys(plain);
		if (!namesOnly) {
			printf(_("Project %s (folder %s)\n"), name, project_root(p));
			printf("%s", _("Secrets in the keyring:\n"));
		}
		/* --names: the names alone, one a line, each once (for a compose file's environment) */
		for (i = 0; i < WMGetPropListItemCount(names); i++) {
			const char *n = WMGetFromPLString(WMGetFromPLArray(names, i));

			if (namesOnly && givenBefore(seen, n, name))
				continue;
			pl_put_str(seen, n, name);
			printf(namesOnly ? "%s\n" : "  %s\n", n);
			any = True;
		}
		if (!namesOnly && !any)
			printf("  %s\n", _("(none)"));
		if (!namesOnly)
			printf("%s", _("Other values of its files:\n"));
		any = False;
		for (i = 0; i < WMGetPropListItemCount(keys); i++) {
			const char *n = WMGetFromPLString(WMGetFromPLArray(keys, i));

			if (!wanted(&a, n) || (namesOnly && givenBefore(seen, n, name)))
				continue;
			pl_put_str(seen, n, name);
			printf(namesOnly ? "%s\n" : "  %s\n", n);
			any = True;
		}
		if (!namesOnly && !any)
			printf("  %s\n", _("(none)"));
		WMReleasePropList(keys);
		wipeSecrets(plain);
		WMReleasePropList(plain);
		WMReleasePropList(names);
		if (answer)
			WMReleasePropList(answer);
		wfree(name);
	}
	WMFreeArray(projects);
	WMReleasePropList(seen);
	freeProjectArgs(&a);
	return 0;
}

/* proxy --secret NAME --to URL --url-variable VAR [--header 'Name: {}'] -- COMMAND: the command run
 * with VAR set to an address of this computer; its requests there go to URL with the secret put in
 * the header by the broker (Authorization: Bearer {}, as RFC 6750 has it, when none is said). The
 * command never gets the secret; the address ends with the command. */
static int proxyCommand(int argc, char **argv)
{
	ProjectArgs a;
	Project *p;
	char *name, *why = NULL;
	WMPropList *request, *answer;
	int at, held = -1, status;
	pid_t pid;

	if (!projectArgs(argc, argv, &a, True) || WMGetArrayItemCount(a.secrets) != 1 || a.to == NULL ||
	    a.variable == NULL) {
		freeProjectArgs(&a);
		return 2;
	}
	at = a.command;
	p = projectOf(&a);
	name = project_name(p);
	project_free(p);
	request = pl_dict("Op", "Proxy", "Project", name, "Name", WMGetFromArray(a.secrets, 0), "To", a.to, "Header",
			  a.header ? a.header : "Authorization: Bearer {}", NULL);
	setenv(a.variable, "", 1);
	answer = proto_ask_held(request, &why, &held);
	WMReleasePropList(request);
	wfree(name);
	if (answer == NULL) {
		fprintf(stderr, "wmkeys: %s\n", why ? why : _("It failed"));
		wfree(why);
		freeProjectArgs(&a);
		return 1;
	}
	setenv(a.variable, pl_get_str(answer, "URL") ? pl_get_str(answer, "URL") : "", 1);
	WMReleasePropList(answer);
	freeProjectArgs(&a);
	core_limit_restore();
	pid = fork();
	if (pid == 0) {
		close(held);
		execvp(argv[at], argv + at);
		fprintf(stderr, "wmkeys: %s: %s\n", argv[at], strerror(errno));
		_exit(errno == ENOENT ? 127 : 126);
	}
	if (pid < 0) {
		fprintf(stderr, "wmkeys: %s\n", strerror(errno));
		close(held);
		return 1;
	}
	/* the command takes the keyboard's interrupt; its end is awaited, then the address ends */
	signal(SIGINT, SIG_IGN);
	signal(SIGQUIT, SIG_IGN);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	close(held);
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

/* --- backups -------------------------------------------------------------------------------- */

#define MAX_BACKUP_FILE (16u << 20)	/* a file of keys larger than this is not one */
#define MAX_SENT (64u << 20)		/* a backup larger than this is not one (the broker's longest line) */
#define HOST_LEN 1025		/* an address written out, at most (RFC 2553's NI_MAXHOST) */
#define SERVICE_LEN 32

/* the files under a folder of the person's keys (its sockets, locks and the like passed over),
 * each {Path: from the home; Mode; Data} added */
static void addFiles(WMPropList *files, const char *home, const char *dir, int *skipped)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		char *path;
		struct stat st;

		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		path = wstrprintf("%s/%s", dir, e->d_name);
		if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			addFiles(files, home, path, skipped);
		} else if (lstat(path, &st) == 0 && S_ISREG(st.st_mode)) {
			size_t n = strlen(home);
			char *bytes;

			if (strncmp(path, home, n) != 0 || path[n] != '/' || st.st_size > (off_t)MAX_BACKUP_FILE ||
			    (bytes = gui_read_file(path, (size_t)st.st_size + 1)) == NULL) {
				(*skipped)++;
			} else {
				char mode[8];
				WMPropList *f;

				snprintf(mode, sizeof(mode), "%o", (unsigned)(st.st_mode & 07777));
				f = pl_dict("Path", path + n + 1, "Mode", mode, NULL);
				pl_put(f, "Data", WMCreatePLDataWithBytes((unsigned char *)bytes, (unsigned)st.st_size));
				memset(bytes, 0, (size_t)st.st_size);
				wfree(bytes);
				WMAddToPLArray(files, f);
				WMReleasePropList(f);
			}
		}
		wfree(path);
	}
	closedir(d);
}

/* the folders of the person's keys, as their programs name them */
WMPropList *keys_files(unsigned parts, int *skipped)
{
	const char *home = getenv("HOME"), *gnupg = getenv("GNUPGHOME");
	WMPropList *files = WMCreatePLArray(NULL);
	char *dir;

	if (home == NULL || *home != '/')
		return files;
	if (parts & KEYS_SSH) {
		dir = wstrprintf("%s/.ssh", home);
		addFiles(files, home, dir, skipped);
		wfree(dir);
	}
	/* the OpenPGP keys and the certificates (gpgsm) both */
	if (parts & KEYS_GNUPG) {
		dir = gnupg && *gnupg ? wstrdup(gnupg) : wstrprintf("%s/.gnupg", home);
		addFiles(files, home, dir, skipped);
		wfree(dir);
	}
	if (!(parts & KEYS_WMKEYS))
		return files;
	if ((dir = wxdguserdir(WXDGConfig, "wmkeys")) != NULL) {
		addFiles(files, home, dir, skipped);
		wfree(dir);
	}
	if ((dir = wxdguserdir(WXDGData, "wmkeys")) != NULL) {
		addFiles(files, home, dir, skipped);
		wfree(dir);
	}
	return files;
}

/* the parts of a backup: those of the keyring (passwords, accounts, projects), the files' (ssh, gnupg,
 * wmkeys) */
static const struct {
	const char *name;
	unsigned files;	/* KEYS_*, 0: a part of the keyring */
} backupParts[] = {
	{ "passwords", 0 }, { "accounts", 0 }, { "projects", 0 },
	{ "ssh", KEYS_SSH }, { "gnupg", KEYS_GNUPG }, { "wmkeys", KEYS_WMKEYS },
};

/* --parts LIST (comma apart; all when not given) and --project NAME, each: the request's Parts and
 * Projects, the files' parts; False when a part is no part (said) */
static Bool backupAsked(int argc, char **argv, WMPropList *request, unsigned *files)
{
	const char *list = option(argc, argv, "--parts");
	WMPropList *parts, *projects = WMCreatePLArray(NULL);
	char *copy, *at, *next;
	int i;

	*files = flag(argc, argv, "--keyring-only") ? 0 : KEYS_ALL;
	for (i = 2; i < argc - 1; i++) {
		if (strcmp(argv[i], "--project") == 0) {
			WMPropList *n = pl_str(argv[++i]);

			WMAddToPLArray(projects, n);
			WMReleasePropList(n);
		}
	}
	if (WMGetPropListItemCount(projects))
		pl_put(request, "Projects", projects);
	else
		WMReleasePropList(projects);
	if (list == NULL)
		return True;
	parts = WMCreatePLArray(NULL);
	*files = 0;
	copy = wstrdup(list);
	for (at = copy; at && *at; at = next) {
		Bool known = False;

		next = strchr(at, ',');
		if (next)
			*next++ = 0;
		for (i = 0; i < (int)(sizeof(backupParts) / sizeof(backupParts[0])); i++) {
			if (strcmp(at, backupParts[i].name) != 0)
				continue;
			known = True;
			if (backupParts[i].files) {
				*files |= backupParts[i].files;
			} else {
				WMPropList *n = pl_str(at);

				WMAddToPLArray(parts, n);
				WMReleasePropList(n);
			}
		}
		if (!known && *at) {
			fprintf(stderr, _("wmkeys: %s is no part of a backup (passwords, accounts, projects, ssh, gnupg, wmkeys)\n"), at);
			wfree(copy);
			WMReleasePropList(parts);
			return False;
		}
	}
	wfree(copy);
	pl_put(request, "Parts", parts);
	return True;
}

/* the keyring and the files of the keys sealed by the broker (the passphrase typed on its window):
 * its answer (new; Backup), NULL when it failed (said) */
static WMPropList *sealedBackup(int argc, char **argv, int *skipped)
{
	WMPropList *request = pl_dict("Op", "Backup", NULL), *answer, *sealed;
	unsigned files;

	*skipped = 0;
	if (!backupAsked(argc, argv, request, &files)) {
		WMReleasePropList(request);
		return NULL;
	}
	pl_put(request, "Files", files ? keys_files(files, skipped) : WMCreatePLArray(NULL));
	printf("%s", _("Type the backup's passphrase in the window that opens.\n"));
	fflush(stdout);
	answer = ask(request);
	sealed = answer ? pl_get(answer, "Backup") : NULL;
	if (answer && (sealed == NULL || !WMIsPLData(sealed))) {
		fprintf(stderr, "wmkeys: %s\n", _("the broker gave no backup"));
		WMReleasePropList(answer);
		return NULL;
	}
	return answer;
}

/* backup [--keyring-only] [FILE]: the keyring and the files of the keys, sealed by a passphrase the
 * person types on the broker's window */
static int backup(int argc, char **argv)
{
	/* no FILE: one named by the computer and the time, in the folder it is run in */
	char *named = operand(argc, argv) ? NULL : backup_file_name();
	const char *path = named ? named : operand(argc, argv);
	WMPropList *answer, *sealed;
	int skipped, fd, status = 0;

	if (access(path, F_OK) == 0) {
		fprintf(stderr, _("wmkeys: %s is there already: choose another name\n"), path);
		wfree(named);
		return 1;
	}
	if ((answer = sealedBackup(argc, argv, &skipped)) == NULL) {
		wfree(named);
		return 1;
	}
	sealed = pl_get(answer, "Backup");
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0 || write(fd, WMGetPLDataBytes(sealed), (size_t)WMGetPLDataLength(sealed)) !=
			      (ssize_t)WMGetPLDataLength(sealed) || fsync(fd) != 0) {
		fprintf(stderr, "wmkeys: %s: %s\n", path, _("the backup can not be written"));
		status = 1;
	} else {
		printf(_("Backup written to %s (%u bytes).\n"), path, WMGetPLDataLength(sealed));
		if (skipped)
			printf(_("%d files were not taken (too large, outside your home, or not readable).\n"), skipped);
	}
	if (fd >= 0)
		close(fd);
	WMReleasePropList(answer);
	wfree(named);
	return status;
}

/* a file of a backup written back under the home: its folders made (0700), never over one there
 * unless replace; True when written */
Bool keys_write_back(const char *home, WMPropList *f, Bool replace, Bool *kept)
{
	const char *rel = pl_get_str(f, "Path"), *mode = pl_get_str(f, "Mode");
	WMPropList *data = pl_get(f, "Data");
	char *path, *slash;
	int fd;
	Bool ok;

	*kept = False;
	if (rel == NULL || *rel == '/' || strstr(rel, "..") || data == NULL || !WMIsPLData(data))
		return False;
	path = wstrprintf("%s/%s", home, rel);
	if (!replace && access(path, F_OK) == 0) {
		*kept = True;
		wfree(path);
		return False;
	}
	slash = strrchr(path, '/');
	*slash = 0;
	{
		char *s;

		for (s = path + 1; *s; s++)
			if (*s == '/') {
				*s = 0;
				mkdir(path, 0700);
				*s = '/';
			}
		mkdir(path, 0700);
	}
	*slash = '/';
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode ? (mode_t)strtol(mode, NULL, 8) & 0777 : 0600);
	ok = fd >= 0 && write(fd, WMGetPLDataBytes(data), (size_t)WMGetPLDataLength(data)) ==
				(ssize_t)WMGetPLDataLength(data) && fsync(fd) == 0;
	if (fd >= 0)
		close(fd);
	if (ok && mode)
		chmod(path, (mode_t)strtol(mode, NULL, 8) & 0777);
	wfree(path);
	return ok;
}

/* a backup (its bytes) opened by the passphrase typed on the broker's window; its items to the
 * keyring, its files back where they were (those there kept, unless replace) */
static int restoreBytes(const unsigned char *bytes, size_t len, Bool replace)
{
	const char *home = getenv("HOME");
	WMPropList *request, *answer, *files;
	int i, written = 0, kept = 0, failed = 0;

	if (home == NULL || *home != '/') {
		fprintf(stderr, "wmkeys: %s\n", _("no home to restore the files in (HOME)"));
		return 1;
	}
	request = pl_dict("Op", "Restore", NULL);
	pl_put(request, "Backup", WMCreatePLDataWithBytes(bytes, (unsigned)len));
	printf("%s", _("Type the backup's passphrase in the window that opens.\n"));
	fflush(stdout);
	answer = ask(request);
	if (answer == NULL)
		return 1;
	files = pl_get(answer, "Files");
	for (i = 0; files && WMIsPLArray(files) && i < WMGetPropListItemCount(files); i++) {
		WMPropList *f = WMGetFromPLArray(files, i), *data = pl_get(f, "Data");
		Bool there;

		if (keys_write_back(home, f, replace, &there))
			written++;
		else if (there)
			kept++;
		else
			failed++;
		if (data && WMIsPLData(data))
			memset((void *)WMGetPLDataBytes(data), 0, (size_t)WMGetPLDataLength(data));
	}
	printf(_("Keyring: %s items made, %s replaced. Files: %d written, %d already there (kept), %d failed.\n"),
	       pl_get_str(answer, "Made") ? pl_get_str(answer, "Made") : "0",
	       pl_get_str(answer, "Replaced") ? pl_get_str(answer, "Replaced") : "0", written, kept, failed);
	if (kept)
		printf("%s", _("Those already there were kept: restore --replace writes over them.\n"));
	WMReleasePropList(answer);
	return failed ? 1 : 0;
}

/* restore [--replace] FILE: the backup opened by the passphrase typed on the broker's window; its
 * items to the keyring, its files back where they were (those there kept, unless --replace) */
static int restore(int argc, char **argv)
{
	const char *path = operand(argc, argv);
	struct stat st;
	char *bytes;
	int status;

	if (path == NULL)
		return 2;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (off_t)MAX_SENT ||
	    (bytes = gui_read_file(path, (size_t)st.st_size + 1)) == NULL) {
		fprintf(stderr, "wmkeys: %s: %s\n", path, _("the backup can not be read"));
		return 1;
	}
	status = restoreBytes((unsigned char *)bytes, (size_t)st.st_size, flag(argc, argv, "--replace"));
	wfree(bytes);
	return status;
}

/* --- from one computer to another --------------------------------------------------------- */

/* A backup goes over the network as it is: sealed (Argon2id, XChaCha20-Poly1305) by the passphrase
 * typed on the sending computer's screen, opened by the same typed on the receiving one's. What
 * comes is opened by that passphrase only, so one sent by anyone else is refused; and what goes
 * by is only as readable as a backup file is. */

/* receive [--port N] [--replace]: one backup awaited on the network, then restored */
static int receive(int argc, char **argv)
{
	const char *port = option(argc, argv, "--port");
	struct addrinfo hints, *ai = NULL;
	struct sockaddr_storage at;
	socklen_t atLen = sizeof(at);
	unsigned char *bytes;
	size_t have = 0;
	int listener, peer, status, yes = 1;
	char host[HOST_LEN], service[SERVICE_LEN];

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET6;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_PASSIVE;
	if (getaddrinfo(NULL, port ? port : "0", &hints, &ai) != 0 || ai == NULL) {
		fprintf(stderr, "wmkeys: %s\n", _("not a port"));
		return 2;
	}
	listener = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, 0);
	if (listener >= 0) {
		int no = 0;

		setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY, &no, sizeof(no));
		setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
	}
	if (listener < 0 || bind(listener, ai->ai_addr, ai->ai_addrlen) != 0 || listen(listener, 1) != 0 ||
	    getsockname(listener, (struct sockaddr *)&at, &atLen) != 0 ||
	    getnameinfo((struct sockaddr *)&at, atLen, NULL, 0, service, sizeof(service), NI_NUMERICSERV) != 0) {
		fprintf(stderr, "wmkeys: %s: %s\n", _("can not listen"), strerror(errno));
		freeaddrinfo(ai);
		if (listener >= 0)
			close(listener);
		return 1;
	}
	freeaddrinfo(ai);
	printf(_("Waiting on port %s. On the other computer: wmkeys send THIS-COMPUTER:%s\n"), service, service);
	{
		struct ifaddrs *ifs, *i;

		if (getifaddrs(&ifs) == 0) {
			for (i = ifs; i; i = i->ifa_next) {
				if (i->ifa_addr == NULL || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK) ||
				    (i->ifa_addr->sa_family != AF_INET && i->ifa_addr->sa_family != AF_INET6) ||
				    getnameinfo(i->ifa_addr, i->ifa_addr->sa_family == AF_INET ? sizeof(struct sockaddr_in) :
				    sizeof(struct sockaddr_in6), host, sizeof(host), NULL, 0, NI_NUMERICHOST) != 0)
					continue;
				printf(strchr(host, ':') ? "  [%s]:%s\n" : "  %s:%s\n", host, service);
			}
			freeifaddrs(ifs);
		}
	}
	fflush(stdout);
	atLen = sizeof(at);
	peer = accept(listener, (struct sockaddr *)&at, &atLen);
	close(listener);
	if (peer < 0) {
		fprintf(stderr, "wmkeys: %s\n", strerror(errno));
		return 1;
	}
	if (getnameinfo((struct sockaddr *)&at, atLen, host, sizeof(host), NULL, 0, NI_NUMERICHOST) == 0)
		printf(_("A backup comes from %s.\n"), host);
	bytes = wmalloc(MAX_SENT);
	for (;;) {
		ssize_t n = read(peer, bytes + have, MAX_SENT - have);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		have += (size_t)n;
		if (have == MAX_SENT)
			break;
	}
	close(peer);
	if (have == 0 || have == MAX_SENT) {
		fprintf(stderr, "wmkeys: %s\n", _("what came is not a backup"));
		wfree(bytes);
		return 1;
	}
	status = restoreBytes(bytes, have, flag(argc, argv, "--replace"));
	wfree(bytes);
	return status;
}

/* send [--keyring-only] HOST:PORT: a backup made (the passphrase typed here) and sent to a computer
 * that awaits it (wmkeys receive) */
static int sendTo(int argc, char **argv)
{
	const char *to = operand(argc, argv), *colon;
	char *host;
	struct addrinfo hints, *ai = NULL, *a;
	WMPropList *answer, *sealed;
	int fd = -1, skipped, status = 1;

	if (to == NULL || (colon = strrchr(to, ':')) == NULL || colon[1] == 0)
		return 2;
	host = to[0] == '[' && colon > to && colon[-1] == ']' ? wstrndup(to + 1, (size_t)(colon - to - 2)) :
								  wstrndup(to, (size_t)(colon - to));
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, colon + 1, &hints, &ai) != 0) {
		fprintf(stderr, "wmkeys: %s: %s\n", to, _("not an address"));
		wfree(host);
		return 2;
	}
	wfree(host);
	answer = sealedBackup(argc, argv, &skipped);
	if (answer == NULL) {
		freeaddrinfo(ai);
		return 1;
	}
	for (a = ai; a && fd < 0; a = a->ai_next) {
		fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
		if (fd >= 0 && connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
			close(fd);
			fd = -1;
		}
	}
	freeaddrinfo(ai);
	sealed = pl_get(answer, "Backup");
	if (fd < 0) {
		fprintf(stderr, "wmkeys: %s: %s\n", to, _("can not be reached (is wmkeys receive waiting there?)"));
	} else {
		const unsigned char *p = WMGetPLDataBytes(sealed);
		size_t left = (size_t)WMGetPLDataLength(sealed);

		signal(SIGPIPE, SIG_IGN);
		while (left > 0) {
			ssize_t n = write(fd, p, left);

			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				break;
			p += n;
			left -= (size_t)n;
		}
		if (left == 0 && shutdown(fd, SHUT_WR) == 0) {
			printf(_("Sent (%u bytes). On the other computer, type the same passphrase.\n"),
			       WMGetPLDataLength(sealed));
			status = 0;
		} else {
			fprintf(stderr, "wmkeys: %s: %s\n", to, _("the backup could not be sent whole"));
		}
		close(fd);
	}
	if (skipped)
		printf(_("%d files were not taken (too large, outside your home, or not readable).\n"), skipped);
	WMReleasePropList(answer);
	return status;
}

/* labels under their heading, one a line (they have spaces) */
static void saidLabels(const char *heading, WMPropList *labels)
{
	int i;

	if (labels == NULL || !WMIsPLArray(labels) || WMGetPropListItemCount(labels) == 0)
		return;
	printf("%s (%d):\n", heading, WMGetPropListItemCount(labels));
	for (i = 0; i < WMGetPropListItemCount(labels); i++) {
		const char *l = WMGetFromPLString(WMGetFromPLArray(labels, i));

		printf("  %s\n", *l ? l : _("(no name)"));
	}
}

/* import-keyring [FILE]: another secrets daemon's keyring file (by default its login keyring,
 * $XDG_DATA_HOME/keyrings/login.keyring), opened by its password on the broker's window; what changes
 * said there, then kept; the file never changed */
static int importKeyring(int argc, char **argv)
{
	const char *given = operand(argc, argv);
	char *path = given ? wstrdup(given) : wxdguserdir(WXDGData, "keyrings/login.keyring"), *bytes;
	const char *base;
	struct stat st;
	WMPropList *request, *answer;

	if (path == NULL || stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (off_t)MAX_SENT ||
	    (bytes = gui_read_file(path, (size_t)st.st_size + 1)) == NULL) {
		fprintf(stderr, "wmkeys: %s: %s\n", path ? path : "keyrings/login.keyring", _("the keyring file can not be read"));
		wfree(path);
		return 1;
	}
	base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	request = pl_dict("Op", "ImportKeyring", "File", path, NULL);
	pl_put(request, "Data", WMCreatePLDataWithBytes((unsigned char *)bytes, (unsigned)st.st_size));
	memset(bytes, 0, (size_t)st.st_size);
	wfree(bytes);
	printf(_("Type the password of %s in the window that opens.\n"), base);
	fflush(stdout);
	answer = ask(request);
	wfree(path);
	if (answer == NULL)
		return 1;
	saidLabels(_("New"), pl_get(answer, "Made"));
	saidLabels(_("Updated"), pl_get(answer, "Changed"));
	saidLabels(_("Already the same"), pl_get(answer, "Same"));
	printf("%s", _("The keyring file was not changed.\n"));
	WMReleasePropList(answer);
	return 0;
}

static void usage(FILE *to)
{
	fprintf(to, "%s",
		_("Usage: wmkeys [COMMAND [OPTIONS]]\n"
		  "Without a command, the window: passwords, accounts, agents, SSH and OpenPGP keys, certificates.\n\n"
		  "  token [--grant-file FILE] [--json]   an access token for the grant ($WMKEYS_GRANT)\n"
		  "  request --agent NAME --account ADDRESS --profile PROFILE [--days N] [--save FILE]\n"
		  "                                       a grant, allowed by the person on the screen\n"
		  "  import-client --account ADDRESS --provider NAME [--testing] FILE\n"
		  "  authorize --account ADDRESS --profile PROFILE\n"
		  "  test --account ADDRESS --profile PROFILE\n"
		  "  revoke --account ADDRESS --profile PROFILE\n"
		  "  revoke-grant ID\n"
		  "  list                                 the accounts, profiles and grants\n"
		  "  providers                            the providers and their profiles\n\n"
		  "  import-env [--env NAME] [--project NAME] [--secret PATTERN]... [--only PATTERN]... [--file FILE]...\n"
		  "             [--choose] [--yes] [--fill] [FILE]...\n"
		  "                                       the project's secrets read from its files (never changed) and\n"
		  "                                       kept in the keyring: the files chosen (--choose), what they hold\n"
		  "                                       listed, then what changes shown before it is kept\n"
		  "                                       (--fill: an example file, its empty secrets asked for)\n"
		  "  update-env [--env NAME] [--only PATTERN]... [--yes]\n"
		  "                                       a project imported already, brought up to date with its files:\n"
		  "                                       what is new, updated, the same, said\n"
		  "  set-secret [--env NAME] [--project NAME] [--show] NAME\n"
		  "                                       a value read (not shown) and kept\n"
		  "  run [--folder DIR] [--env NAME] [--only PATTERN]... [--pass FLAG] [--] COMMAND...\n"
		  "                                       the command, given the project's variables (its secrets once you\n"
		  "                                       allow it); --pass FLAG puts FLAG NAME in place of {} for each\n"
		  "                                       (podman run: --pass -e -- podman run {} IMAGE)\n"
		  "  vars [--folder DIR] [--env NAME] [--names]\n"
		  "                                       the names of the project's variables, no value (--names: one a line)\n\n"
		  "  backup [--keyring-only] [--parts LIST] [--project NAME]... [FILE]\n"
		  "                                       the keyring and the files of your keys, sealed by a passphrase you\n"
		  "                                       type in the window that opens; all, or the parts listed: passwords,\n"
		  "                                       accounts, projects, ssh, gnupg, wmkeys (--project: those alone)\n"
		  "  restore [--replace] FILE            a backup opened by its passphrase: the keyring's items kept,\n"
		  "                                       the files written back (those there kept, unless --replace)\n"
		  "  import-keyring [FILE]               another program's keyring file ($XDG_DATA_HOME/keyrings/login.keyring),\n"
		  "                                       its password typed in the window that opens; never changed\n"
		  "  send [--keyring-only] HOST:PORT     a backup sent to a computer where wmkeys receive waits\n"
		  "  receive [--port N] [--replace]      a backup awaited from wmkeys send, then restored\n\n"
		  "  proxy --secret NAME --to URL --url-variable VAR [--header 'NAME: {}'] -- COMMAND\n"
		  "                                       the command run with VAR set to an address of this computer;\n"
		  "                                       its requests there go to URL with the secret in the header\n"
		  "                                       (Authorization: Bearer {}): the command never gets it\n"));
}

int cli_main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : NULL;
	int status;

	if (cmd == NULL)
		return -1;
	if (strcmp(cmd, "token") == 0)
		status = token(argc, argv);
	else if (strcmp(cmd, "request") == 0)
		status = request(argc, argv);
	else if (strcmp(cmd, "import-client") == 0)
		status = importClient(argc, argv);
	else if (strcmp(cmd, "authorize") == 0)
		status = accountOp(argc, argv, "Authorize");
	else if (strcmp(cmd, "test") == 0)
		status = accountOp(argc, argv, "Test");
	else if (strcmp(cmd, "revoke") == 0)
		status = accountOp(argc, argv, "Revoke");
	else if (strcmp(cmd, "revoke-grant") == 0)
		status = revokeGrant(argc > 2 ? argv[2] : NULL);
	else if (strcmp(cmd, "list") == 0)
		status = list();
	else if (strcmp(cmd, "providers") == 0)
		status = providers();
	else if (strcmp(cmd, "import-env") == 0)
		status = importEnv(argc, argv, False);
	else if (strcmp(cmd, "update-env") == 0)
		status = importEnv(argc, argv, True);
	else if (strcmp(cmd, "set-secret") == 0)
		status = setSecret(argc, argv);
	else if (strcmp(cmd, "run") == 0)
		status = runCommand(argc, argv);
	else if (strcmp(cmd, "backup") == 0)
		status = backup(argc, argv);
	else if (strcmp(cmd, "restore") == 0)
		status = restore(argc, argv);
	else if (strcmp(cmd, "vars") == 0)
		status = listVars(argc, argv);
	else if (strcmp(cmd, "proxy") == 0)
		status = proxyCommand(argc, argv);
	else if (strcmp(cmd, "import-keyring") == 0)
		status = importKeyring(argc, argv);
	else if (strcmp(cmd, "send") == 0)
		status = sendTo(argc, argv);
	else if (strcmp(cmd, "receive") == 0)
		status = receive(argc, argv);
	else if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
		usage(stdout);
		return 0;
	} else
		return -1;
	if (status == 2)
		usage(stderr);
	return status;
}
