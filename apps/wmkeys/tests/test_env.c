/*
 * test_env.c -- a project's files read as the dotenv readers do; what wmkeys knows of a project
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "../gui.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

App app;

static char dir[256], proj[300], path[340];

static void writeFile(const char *p, const char *text)
{
	FILE *f = fopen(p, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static char *readAll(const char *p)
{
	FILE *f = fopen(p, "r");
	char buf[8192];
	size_t n = 0;

	if (f) {
		n = fread(buf, 1, sizeof(buf) - 1, f);
		fclose(f);
	}
	buf[n] = 0;
	return wstrdup(buf);
}

static const char *val(WMPropList *d, const char *k)
{
	const char *v = pl_get_str(d, k);

	return v ? v : "(none)";
}

static const char *const sample = "# the database\n"
				  "export DB_PASS = s3cret # not part of it\n"
				  "API_KEY=\"a\\\"b\\nc\"\n"
				  "PEM='-----BEGIN-----\nline\n-----END-----'\n"
				  "URL=postgres://u:${DB_PASS}@h/db\n"
				  "EMPTY=\n"
				  "HASH=a#b\n"
				  "not a variable\n"
				  "PORT=8080\n";

/* every value a secret (nothing said of the project); the file not changed */
static void testRead(void)
{
	char *why = NULL, *after;
	EnvFile *f;
	WMPropList *s;

	writeFile(path, sample);
	f = env_read(path, &why);
	CHECK(f != NULL);
	if (f == NULL)
		return;
	s = env_secrets(f, NULL);
	CHECK_STR(val(s, "DB_PASS"), "s3cret");
	CHECK_STR(val(s, "API_KEY"), "a\"b\nc");
	CHECK_STR(val(s, "PEM"), "-----BEGIN-----\nline\n-----END-----");
	CHECK_STR(val(s, "HASH"), "a#b");
	CHECK_STR(val(s, "PORT"), "8080");
	/* one that names another is made by the reader; one empty has nothing */
	CHECK(pl_get(s, "URL") == NULL && pl_get(s, "EMPTY") == NULL);
	CHECK_INT(WMGetPropListItemCount(s), 5);
	WMReleasePropList(s);
	env_free(f);
	after = readAll(path);
	CHECK_STR(after, sample);
	wfree(after);
}

/* what is said of a project: its name, files, secrets (patterns), environments; kept by wmkeys,
 * found from a folder under it; nothing written in the project */
static void testProject(void)
{
	char *why = NULL, *name, sub[400], *listed;
	Project *p = project_find(proj, NULL);
	WMPropList *files, *s, *o;
	EnvFile *f;

	CHECK(!project_known(p));
	name = project_name(p);
	CHECK_STR(name, "app");
	wfree(name);
	project_set_name(p, "gcdm-api");
	project_add_secret(p, "*_PASS");
	project_add_secret(p, "API_KEY");
	CHECK(project_is_secret(p, "DB_PASS") && project_is_secret(p, "API_KEY") && !project_is_secret(p, "PORT"));
	f = env_read(path, &why);
	s = env_secrets(f, p);
	o = env_plain(f, p);
	CHECK_INT(WMGetPropListItemCount(s), 2);
	CHECK(pl_get(o, "PORT") && pl_get(o, "PEM") && pl_get(o, "DB_PASS") == NULL);
	WMReleasePropList(s);
	WMReleasePropList(o);
	env_free(f);
	CHECK(project_save(p, &why));
	project_free(p);

	/* the project's folder has nothing new */
	snprintf(sub, sizeof(sub), "%s/.wmkeys", proj);
	CHECK(access(sub, F_OK) != 0);

	/* from a folder under it: the same project */
	snprintf(sub, sizeof(sub), "%s/src", proj);
	mkdir(sub, 0700);
	snprintf(sub + strlen(sub), sizeof(sub) - strlen(sub), "/deep");
	mkdir(sub, 0700);
	p = project_find(sub, NULL);
	CHECK(project_known(p));
	CHECK_STR(project_root(p), proj);
	name = project_name(p);
	CHECK_STR(name, "gcdm-api");
	wfree(name);
	files = project_files(p);
	CHECK(WMGetPropListItemCount(files) == 1 && strcmp(WMGetFromPLString(WMGetFromPLArray(files, 0)), ".env") == 0);
	WMReleasePropList(files);
	project_free(p);

	/* an environment: its own name in the keyring, files (else .env.NAME), the project's secrets */
	p = project_find(proj, "dev");
	name = project_name(p);
	CHECK_STR(name, "gcdm-api/dev");
	wfree(name);
	files = project_files(p);
	CHECK(strcmp(WMGetFromPLString(WMGetFromPLArray(files, 0)), ".env.dev") == 0);
	WMReleasePropList(files);
	CHECK(project_is_secret(p, "X_PASS") && !project_is_secret(p, "PORT"));
	files = WMCreatePLArray(pl_str("config/dev.env"), NULL);
	project_set_files(p, files);
	WMReleasePropList(files);
	project_add_secret(p, "PORT");
	CHECK(project_is_secret(p, "PORT") && !project_is_secret(p, "X_PASS"));
	CHECK(project_save(p, &why));
	project_free(p);

	p = project_find(proj, "dev");
	files = project_files(p);
	CHECK(strcmp(WMGetFromPLString(WMGetFromPLArray(files, 0)), "config/dev.env") == 0);
	WMReleasePropList(files);
	project_free(p);

	/* kept in wmkeys' own file, 0600 */
	snprintf(sub, sizeof(sub), "%s/config/wmkeys/projects", dir);
	listed = readAll(sub);
	CHECK(strstr(listed, proj) && strstr(listed, "gcdm-api") && strstr(listed, "config/dev.env"));
	CHECK(strstr(listed, "s3cret") == NULL);
	wfree(listed);
	{
		struct stat st;

		CHECK(stat(sub, &st) == 0 && (st.st_mode & 077) == 0);
	}
}

int main(void)
{
	char cmd[300];

	WMInitializeApplication("test_env", NULL, NULL);
	snprintf(dir, sizeof(dir), "/tmp/wmkeys-env-%ld", (long)getpid());
	mkdir(dir, 0700);
	snprintf(cmd, sizeof(cmd), "%s/config", dir);
	setenv("XDG_CONFIG_HOME", cmd, 1);
	snprintf(proj, sizeof(proj), "%s/app", dir);
	mkdir(proj, 0700);
	snprintf(path, sizeof(path), "%s/.env", proj);
	RUN(testRead);
	RUN(testProject);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	if (system(cmd) != 0)
		fprintf(stderr, "could not remove %s\n", dir);
	return testsDone();
}
