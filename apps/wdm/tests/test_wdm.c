/*
 * test_wdm.c -- what the programs of wdm share: the lines they exchange,
 * the settings, the sessions, what is remembered of each person
 *
 * PAM is never called here: a wrong password in a test would count
 * against the account (pam_faillock).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "../wdm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test.h"

#define STATE "tests/state"
#define DATA "tests/data"

int wdm_debugging;

void wdm_log(const char *fmt, ...)
{
	(void)fmt;
}

void wdm_debug(const char *fmt, ...)
{
	(void)fmt;
}

static void writeFile(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

/* fields with tabs, newlines and backslashes go through whole */
static void testProtocol(void)
{
	int sv[2];
	WDMReader r;
	char *f[WDM_MAX_FIELDS], out[64];
	int n;

	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
	CHECK_INT(wdm_send(sv[0], WDM_MSG_ANSWER, "pa\tss\\word\n2", NULL), 0);
	CHECK_INT(wdm_send(sv[0], WDM_MSG_START, "waymaker", "pt_BR.UTF-8", "br", NULL), 0);
	CHECK_INT(wdm_send(sv[0], WDM_MSG_CANCEL, NULL), 0);
	memset(&r, 0, sizeof(r));
	CHECK_INT(wdm_read(sv[1], &r), 0);
	n = wdm_next(&r, f, WDM_MAX_FIELDS);
	CHECK_INT(n, 2);
	CHECK_STR(f[0], WDM_MSG_ANSWER);
	CHECK_STR(f[1], "pa\tss\\word\n2");
	n = wdm_next(&r, f, WDM_MAX_FIELDS);
	CHECK_INT(n, 4);
	CHECK_STR(f[1], "waymaker");
	CHECK_STR(f[3], "br");
	n = wdm_next(&r, f, WDM_MAX_FIELDS);
	CHECK_INT(n, 1);
	CHECK_STR(f[0], WDM_MSG_CANCEL);
	CHECK_INT(wdm_next(&r, f, WDM_MAX_FIELDS), 0);
	/* the other end gone */
	close(sv[0]);
	CHECK_INT(wdm_read(sv[1], &r), -1);
	close(sv[1]);
	CHECK_INT(wdm_escape("a\tb", out, sizeof(out)), 4);
	CHECK_STR(out, "a\\tb");
	CHECK_INT(wdm_escape("long text", out, 4), -1);
}

/* the settings: defaults, the file, bad values refused */
static void testConfig(void)
{
	mkdir(STATE, 0755);
	writeFile(STATE "/WDM", "{ TimedLoginDelay = 15; AllowedFailures = 0; DisableUserList = YES; "
				"ExcludeUsers = \"root, guest\"; DefaultSession = example; Clock24Hour = maybe; }");
	setenv(WDM_CONFIG_ENV, STATE "/WDM", 1);
	wdm_config_load();
	CHECK_INT(wdm_int("TimedLoginDelay"), 15);
	CHECK_INT(wdm_int("AllowedFailures"), 3);	/* 0 is below its range: the default */
	CHECK(wdm_bool("DisableUserList"));
	CHECK(wdm_bool("Clock24Hour"));	/* not a boolean: the default */
	CHECK_STR(wdm_string("DefaultSession"), "example");
	CHECK_STR(wdm_string("GreeterUser"), "wdm");
	CHECK(wdm_list_has("ExcludeUsers", "guest"));
	CHECK(!wdm_list_has("ExcludeUsers", "gues"));
	CHECK(wdm_valid("FirstVT", "7"));
	CHECK(!wdm_valid("FirstVT", "0"));
	CHECK(!wdm_valid("FirstVT", "7x"));
	CHECK(!wdm_valid("NoSuchKey", "YES"));
	CHECK(!wdm_valid("BannerMessageText", "two\nlines"));
	unlink(STATE "/WDM");
}

static void testNames(void)
{
	CHECK(wdm_safe_name("leandro"));
	CHECK(wdm_safe_name("ana.maria_2"));
	CHECK(!wdm_safe_name("../etc"));
	CHECK(!wdm_safe_name(".hidden"));
	CHECK(!wdm_safe_name("-rf"));
	CHECK(!wdm_safe_name("a/b"));
	CHECK(!wdm_safe_name(""));
	CHECK(wdm_user_dir("../x", 0) == NULL);
}

/* what each person chose last */
static void testState(void)
{
	char *v;

	setenv(WDM_STATE_ENV, STATE, 1);
	CHECK_STR(wdm_state_dir(), STATE);
	wdm_set_user_state("ana", "waymaker", "pt_BR.UTF-8", "br");
	v = wdm_user_state("ana", "Session");
	CHECK_STR(v, "waymaker");
	wfree(v);
	v = wdm_user_state("ana", "Layout");
	CHECK_STR(v, "br");
	wfree(v);
	/* a later choice keeps what it does not say */
	wdm_set_user_state("ana", "example", NULL, NULL);
	v = wdm_user_state("ana", "Session");
	CHECK_STR(v, "example");
	wfree(v);
	v = wdm_user_state("ana", "Language");
	CHECK_STR(v, "pt_BR.UTF-8");
	wfree(v);
	CHECK(wdm_user_state("nobody-here", "Session") == NULL);
	wdm_set_last_user("ana");
	v = wdm_last_user();
	CHECK_STR(v, "ana");
	wfree(v);
	wdm_set_last_user("../../etc");	/* refused */
	v = wdm_last_user();
	CHECK_STR(v, "ana");
	wfree(v);
}

/* the .desktop files of the sessions */
static void testSessions(void)
{
	WMArray *list;
	const WDMSession *s;
	char *clean;

	mkdir(DATA, 0755);
	mkdir(DATA "/wayland-sessions", 0755);
	mkdir(DATA "/xsessions", 0755);
	writeFile(DATA "/wayland-sessions/waymaker.desktop",
		  "[Desktop Entry]\nName=Waymaker\nComment=Window Maker on Wayland\nExec=waymaker\n"
		  "DesktopNames=Waymaker;wlroots\nType=Application\n");
	writeFile(DATA "/wayland-sessions/example.desktop",
		  "[Desktop Entry]\nName=Example\nExec=example-session %U\nDesktopNames=Example\n");
	writeFile(DATA "/wayland-sessions/hidden.desktop", "[Desktop Entry]\nName=Hidden\nExec=x\nHidden=true\n");
	writeFile(DATA "/wayland-sessions/missing.desktop",
		  "[Desktop Entry]\nName=Missing\nExec=x\nTryExec=/nonexistent/program\n");
	writeFile(DATA "/xsessions/example.desktop", "[Desktop Entry]\nName=Example on Xorg\nExec=example-session\n");
	{
		/* absolute: relative directories are refused */
		char cwd[1024], dirs[1100];

		CHECK(getcwd(cwd, sizeof(cwd)) != NULL);
		snprintf(dirs, sizeof(dirs), "%s/%s", cwd, DATA);
		setenv("XDG_DATA_DIRS", dirs, 1);
	}
	list = wdm_sessions(1, 0);
	CHECK_INT(WMGetArrayItemCount(list), 2);
	s = wdm_find_session(list, "waymaker");
	CHECK(s != NULL);
	if (s) {
		CHECK_STR(s->desktopNames, "Waymaker:wlroots");
		CHECK_STR(s->exec, "waymaker");
		CHECK(!s->x11);
	}
	s = wdm_find_session(list, "example");
	CHECK(s && strcmp(s->exec, "example-session") == 0);
	CHECK(wdm_find_session(list, "hidden") == NULL);
	CHECK(wdm_find_session(list, "missing") == NULL);
	wdm_free_sessions(list);
	clean = WMDesktopExecWithoutFieldCodes("prog --file %f %% %U");
	CHECK_STR(clean, "prog --file  %");
	wfree(clean);
	unlink(DATA "/wayland-sessions/waymaker.desktop");
	unlink(DATA "/wayland-sessions/example.desktop");
	unlink(DATA "/wayland-sessions/hidden.desktop");
	unlink(DATA "/wayland-sessions/missing.desktop");
	unlink(DATA "/xsessions/example.desktop");
}

int main(void)
{
	RUN(testProtocol);
	RUN(testConfig);
	RUN(testNames);
	RUN(testState);
	RUN(testSessions);
	return testsDone();
}
