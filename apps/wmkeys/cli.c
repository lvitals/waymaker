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
		  "  providers                            the providers and their profiles\n"));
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
	else if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
		usage(stdout);
		return 0;
	} else
		return -1;
	if (status == 2)
		usage(stderr);
	return status;
}
