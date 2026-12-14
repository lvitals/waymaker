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
 *   wmkeys import-env [--env NAME] [--project NAME] [--secret PATTERN]...
 *                     [--file FILE]... [FILE]...
 *        the values of the project's secrets, read from its files (never
 *        changed), kept in the keyring, sealed; what is said of the
 *        project kept by wmkeys ($XDG_CONFIG_HOME/wmkeys/projects)
 *   wmkeys set-secret [--env NAME] [--project NAME] NAME
 *        a value read (not shown) and kept
 *   wmkeys run [--env NAME] [--project NAME] [--] COMMAND...
 *        the command, given every secret the project has, once the
 *        person allows it on the screen
 *
 * The exit status is 0 when it worked, 1 when it failed (why on the
 * standard error), 2 for arguments it does not know.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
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
			if (strcmp(argv[i], "--testing") != 0 && strcmp(argv[i], "--json") != 0)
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
} wait;

static void found(WMArray *items, const char *why, void *data)
{
	(void)data;
	wait.items = items;
	wait.why = why ? wstrdup(why) : NULL;
	wait.done = True;
}

static void deleted(const char *why, void *data)
{
	(void)data;
	wait.why = why ? wstrdup(why) : NULL;
	wait.done = True;
}

static void run(void)
{
	while (!wait.done)
		WHandleEvents(-1);
	wait.done = False;
}

static WMArray *search(WMPropList *attrs)
{
	WMSecretsSearch(attrs, found, NULL);
	WMReleasePropList(attrs);
	run();
	if (wait.items == NULL) {
		fprintf(stderr, "wmkeys: %s\n", wait.why ? wait.why : _("It failed"));
		wfree(wait.why);
		wait.why = NULL;
	}
	return wait.items;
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
		if (wait.why) {
			fprintf(stderr, "wmkeys: %s\n", wait.why);
			wfree(wait.why);
			wait.why = NULL;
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
	int command;	/* run: where the command begins */
} ProjectArgs;

/* False: what is not understood (the usage said) */
static Bool projectArgs(int argc, char **argv, ProjectArgs *a, Bool command)
{
	int i;

	memset(a, 0, sizeof(*a));
	a->secrets = WMCreateArray(4);
	a->files = WMCreateArray(4);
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
}

/* the project of the folder, changed by the options given */
static Project *projectOf(ProjectArgs *a)
{
	Project *p = project_find(".", a->env);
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
static Bool keepSecrets(const char *project, WMPropList *secrets)
{
	WMPropList *request = pl_dict("Op", "PutSecrets", "Project", project, NULL), *answer;

	pl_put(request, "Secrets", WMRetainPropList(secrets));
	answer = ask(request);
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

/* the names of a dictionary's keys, joined (new) */
static char *joinedKeys(WMPropList *d)
{
	WMPropList *keys = WMGetPLDictionaryKeys(d);
	char *out = wstrdup(""), *t;
	int i;

	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		t = wstrprintf("%s%s%s", out, i ? " " : "", WMGetFromPLString(WMGetFromPLArray(keys, i)));
		wfree(out);
		out = t;
	}
	WMReleasePropList(keys);
	return out;
}

/* import-env [--env NAME] [--project NAME] [--secret PATTERN]... [--file FILE]... [FILE]...:
 * the values of the project's secrets, read from its files, kept in the keyring; the files are
 * not changed; what is said of the project (its files, its secrets) is kept by wmkeys */
static int importEnv(int argc, char **argv)
{
	ProjectArgs a;
	Project *p;
	WMPropList *files, *all, *plain;
	char *why = NULL, *name;
	int i, status = 0, read = 0;

	if (!projectArgs(argc, argv, &a, False)) {
		freeProjectArgs(&a);
		return 2;
	}
	p = projectOf(&a);
	name = project_name(p);
	files = project_files(p);
	all = WMCreatePLDictionary(NULL, NULL);
	plain = WMCreatePLDictionary(NULL, NULL);
	/* in order: a later file's value is the one the readers keep */
	for (i = 0; i < WMGetPropListItemCount(files); i++) {
		char *path = project_file_path(p, WMGetFromPLString(WMGetFromPLArray(files, i)));
		EnvFile *f = env_read(path, &why);

		if (f == NULL) {
			fprintf(stderr, "wmkeys: %s\n", why);
			wfree(why);
			why = NULL;
		} else {
			WMPropList *s = env_secrets(f, p), *o = env_plain(f, p);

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
	} else if (WMGetPropListItemCount(all) == 0) {
		printf(_("Project \"%s\": no secret with a value in its files\n"), name);
	} else if (!keepSecrets(name, all)) {
		status = 1;
	} else if (!project_save(p, &why)) {
		fprintf(stderr, "wmkeys: %s\n", why);
		wfree(why);
		status = 1;
	} else {
		char *kept = joinedKeys(all);

		printf(_("Project \"%s\" (%s): kept in the keyring: %s\n"), name, project_root(p), kept);
		wfree(kept);
		if (WMGetPropListItemCount(plain)) {
			kept = joinedKeys(plain);
			printf(_("Not secrets (left to the files): %s\n"), kept);
			wfree(kept);
		}
		printf("%s", _("The project's files were not changed: their values can be taken out of them, "
			       "\"wmkeys run -- COMMAND\" gives them to the command.\n"));
	}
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
static char *readValue(const char *name)
{
	char buf[16384];
	struct termios old, quiet;
	Bool tty = isatty(STDIN_FILENO);
	char *value;

	if (tty) {
		fprintf(stderr, _("Value of %s: "), name);
		fflush(stderr);
		tcgetattr(STDIN_FILENO, &old);
		quiet = old;
		quiet.c_lflag &= ~(tcflag_t)ECHO;
		tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
	}
	if (fgets(buf, sizeof(buf), stdin) == NULL)
		buf[0] = 0;
	if (tty) {
		tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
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
	value = readValue(a.name);
	secrets = pl_dict(a.name, value, NULL);
	wipeText(value);
	wfree(value);
	if (!keepSecrets(name, secrets)) {
		status = 1;
	} else if (!project_save(p, &why)) {
		fprintf(stderr, "wmkeys: %s\n", why);
		wfree(why);
		status = 1;
	}
	wipeSecrets(secrets);
	WMReleasePropList(secrets);
	wfree(name);
	project_free(p);
	freeProjectArgs(&a);
	return status;
}

/* run [--env NAME] [--project NAME] [--] COMMAND...: the command given every secret the project
 * has in the keyring, once the person allows it; it replaces wmkeys (its status is the command's) */
static int runCommand(int argc, char **argv)
{
	ProjectArgs a;
	Project *p;
	char *name;
	WMPropList *answer, *names, *request, *secrets, *keys;
	int i, at;

	if (!projectArgs(argc, argv, &a, True)) {
		freeProjectArgs(&a);
		return 2;
	}
	at = a.command;
	p = projectOf(&a);
	name = project_name(p);
	project_free(p);
	freeProjectArgs(&a);
	answer = ask(pl_dict("Op", "SecretNames", "Project", name, NULL));
	if (answer == NULL) {
		wfree(name);
		return 1;
	}
	names = pl_get(answer, "Names");
	if (names == NULL || WMGetPropListItemCount(names) == 0) {
		fprintf(stderr, _("wmkeys: the project \"%s\" has no secret in the keyring (wmkeys import-env)\n"), name);
		WMReleasePropList(answer);
		wfree(name);
		return 1;
	}
	request = pl_dict("Op", "RunSecrets", "Project", name, NULL);
	pl_put(request, "Names", WMRetainPropList(names));
	WMReleasePropList(answer);
	answer = ask(request);
	wfree(name);
	if (answer == NULL)
		return 1;
	secrets = pl_get(answer, "Secrets");
	keys = secrets ? WMGetPLDictionaryKeys(secrets) : NULL;
	for (i = 0; keys && i < WMGetPropListItemCount(keys); i++) {
		const char *n = WMGetFromPLString(WMGetFromPLArray(keys, i));

		setenv(n, pl_get_str(secrets, n), 1);
	}
	if (keys)
		WMReleasePropList(keys);
	if (secrets)
		wipeSecrets(secrets);
	WMReleasePropList(answer);
	core_limit_restore();
	execvp(argv[at], argv + at);
	fprintf(stderr, "wmkeys: %s: %s\n", argv[at], strerror(errno));
	return errno == ENOENT ? 127 : 126;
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
		  "  import-env [--env NAME] [--project NAME] [--secret PATTERN]... [--file FILE]... [FILE]...\n"
		  "                                       the project's secrets read from its files (never changed)\n"
		  "                                       and kept in the keyring\n"
		  "  set-secret [--env NAME] [--project NAME] NAME\n"
		  "                                       a value read (not shown) and kept\n"
		  "  run [--env NAME] [--project NAME] [--] COMMAND...\n"
		  "                                       the command, given the project's secrets once you allow it\n"));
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
		status = importEnv(argc, argv);
	else if (strcmp(cmd, "set-secret") == 0)
		status = setSecret(argc, argv);
	else if (strcmp(cmd, "run") == 0)
		status = runCommand(argc, argv);
	else if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
		usage(stdout);
		return 0;
	} else
		return -1;
	if (status == 2)
		usage(stderr);
	return status;
}
