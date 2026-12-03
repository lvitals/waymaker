/*
 * test_accounts.c -- the accounts of people, their names and pictures (WAccounts.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <WINGs/WAccounts.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test.h"
#include "testui.h"

#define DIR "tests/accounts.tmp"
#define AVATAR_SIZE 48

static void writeFile(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void setUp(void)
{
	mkdir(DIR, 0755);
	mkdir(DIR "/as", 0755);
	mkdir(DIR "/as/users", 0755);
	mkdir(DIR "/as/icons", 0755);
	mkdir(DIR "/home", 0755);
	mkdir(DIR "/home/bia", 0755);
	writeFile(DIR "/passwd",
		  "root:x:0:0:root:/root:/bin/bash\n"
		  "daemon:x:2:2::/:/usr/bin/nologin\n"
		  "zeca:x:1001:1001:Zeca Pagodinho,,,:" DIR "/home/zeca:/bin/bash\n"
		  "bia:x:1000:1000:Beatriz Silva:" DIR "/home/bia:/bin/zsh\n"
		  "svc:x:1002:1002:Service:/srv:/bin/false\n"
		  "hidden:x:1003:1003:Hidden One:/home/hidden:/bin/sh\n"
		  "nobody:x:65534:65534:Nobody:/:/bin/sh\n"
		  "# a comment\n");
	writeFile(DIR "/login.defs", "# defaults\nUID_MIN\t\t\t 1000\n");
	writeFile(DIR "/as/users/hidden", "[User]\nSystemAccount=true\n");
	writeFile(DIR "/as/users/zeca", "[User]\nSession=waymaker\nLanguage=pt_BR.UTF-8\n");
	W_SetAccountsServiceRoot(DIR "/as", DIR "/login.defs");
}

static void testList(void)
{
	WMArray *list;
	WMUserAccount *a;

	setUp();
	CHECK_INT(WMMinimumPeopleUid(), 1000);
	list = WMReadUserAccounts(DIR "/passwd", 0);
	/* people only, sorted by their full names; the hidden one left out */
	CHECK_INT(WMGetArrayItemCount(list), 2);
	a = WMGetFromArray(list, 0);
	CHECK_STR(a->name, "bia");
	CHECK_STR(a->realName, "Beatriz Silva");
	a = WMGetFromArray(list, 1);
	CHECK_STR(a->name, "zeca");
	CHECK_STR(a->realName, "Zeca Pagodinho");
	CHECK_INT(a->uid, 1001);
	WMFreeUserAccounts(list);
	CHECK(!WMIsLoginShell("/usr/sbin/nologin"));
	CHECK(!WMIsLoginShell("/bin/false"));
	CHECK(WMIsLoginShell("/bin/bash"));
	a = WMGetUserAccount(DIR "/passwd", "root");
	CHECK(a && a->uid == 0);
	WMFreeUserAccount(a);
	CHECK(WMGetUserAccount(DIR "/passwd", "ghost") == NULL);
}

static void testService(void)
{
	char *v;

	setUp();
	v = WMUserAccountServiceValue("zeca", "Session");
	CHECK_STR(v, "waymaker");
	wfree(v);
	v = WMUserAccountServiceValue("zeca", "Language");
	CHECK_STR(v, "pt_BR.UTF-8");
	wfree(v);
	CHECK(WMUserAccountServiceValue("bia", "Session") == NULL);
	CHECK(WMUserAccountServiceValue("../etc", "Session") == NULL);
}

/* the picture: AccountsService's, else ~/.face; a pixmap of initials without one */
static void testPicture(void)
{
	WMUserAccount *bia, *zeca;
	WMPixmap *pix;
	RImage *img;
	char *p;

	setUp();
	bia = WMGetUserAccount(DIR "/passwd", "bia");
	zeca = WMGetUserAccount(DIR "/passwd", "zeca");
	CHECK(WMUserAccountPicture(bia) == NULL);
	img = RCreateImage(8, 8, False);
	RSaveImage(img, DIR "/home/bia/.face", "PNG");
	p = WMUserAccountPicture(bia);
	CHECK_STR(p, DIR "/home/bia/.face");
	wfree(p);
	RSaveImage(img, DIR "/as/icons/bia", "PNG");
	RReleaseImage(img);
	p = WMUserAccountPicture(bia);
	CHECK_STR(p, DIR "/as/icons/bia");
	wfree(p);
	tOpenScreen();
	pix = WMCreateUserAccountPixmap(tScreen, bia, AVATAR_SIZE);
	CHECK(pix && WMGetPixmapSize(pix).width == AVATAR_SIZE);
	WMReleasePixmap(pix);
	pix = WMCreateUserAccountPixmap(tScreen, zeca, AVATAR_SIZE);
	CHECK(pix && WMGetPixmapSize(pix).height == AVATAR_SIZE);
	WMReleasePixmap(pix);
	tCloseScreen();
	WMFreeUserAccount(bia);
	WMFreeUserAccount(zeca);
	unlink(DIR "/as/icons/bia");
	unlink(DIR "/home/bia/.face");
}

/* the picture set by the person (~/.face, square), and the login manager's copy looked at first */
static void testSetPicture(void)
{
	WMUserAccount *bia;
	RImage *img;
	char *p;

	setUp();
	bia = WMGetUserAccount(DIR "/passwd", "bia");
	img = RCreateImage(40, 20, False);
	RSaveImage(img, DIR "/wide.png", "PNG");
	RReleaseImage(img);
	CHECK(WMSetUserAccountPicture(DIR "/home/bia", DIR "/wide.png"));
	img = RLoadImage(DIR "/home/bia/.face", 0);
	CHECK(img && img->width == WMUserPictureSize && img->height == WMUserPictureSize);
	if (img)
		RReleaseImage(img);
	CHECK(!WMSetUserAccountPicture(DIR "/home/bia", DIR "/nonexistent.png"));
	p = WMUserAccountPicture(bia);
	CHECK_STR(p, DIR "/home/bia/.face");
	wfree(p);
	mkdir(DIR "/faces", 0755);
	writeFile(DIR "/faces/bia", "not empty");
	WMSetUserPictureFolder(DIR "/faces");
	p = WMUserAccountPicture(bia);
	CHECK_STR(p, DIR "/faces/bia");
	wfree(p);
	WMSetUserPictureFolder(NULL);
	unlink(DIR "/faces/bia");
	CHECK(WMSetUserAccountPicture(DIR "/home/bia", NULL));
	p = WMUserAccountPicture(bia);
	CHECK(p == NULL);
	wfree(p);
	WMFreeUserAccount(bia);
}

/* the password changed through passwd on a terminal of its own (a passwd of the test's) */
static void testPassword(void)
{
	char error[256];

	W_SetPasswdProgram("tests/fakepasswd");
	CHECK(WMChangeOwnPassword("old", "s3cret!", error, sizeof(error)));
	CHECK(!WMChangeOwnPassword("wrong", "s3cret!", error, sizeof(error)));
	CHECK_STR(error, "passwd: password unchanged");
	/* too short: asked again, refused, its reason given */
	CHECK(!WMChangeOwnPassword("old", "ab", error, sizeof(error)));
	CHECK_STR(error, "BAD PASSWORD: The password is shorter than 4 characters");
	W_SetPasswdProgram(NULL);
}

static void testSuggest(void)
{
	static const struct {
		const char *name, *login;
	} cases[] = {
		{ "Leandro Vital", "leandro" },
		{ "  \xc3\x81lvaro Concei\xc3\xa7\xc3\xa3o", "alvaro" },	/* Álvaro Conceição */
		{ "Jo\xc3\xa3o", "joao" },
		{ "\xc5\xa0imon", "simon" },	/* Š, out of Latin-1 */
		{ "D'\xc3\x81vila", "davila" },	/* D'Ávila */
		{ "Mary-Jane Doe", "mary-jane" },
		{ "42 Anna2", "anna2" },	/* a letter first */
		{ "\xce\x91\xce\xbb\xce\xad\xce\xbe\xce\xb7\xcf\x82", "" },	/* Greek: no Latin letter */
		{ "", "" },
	};
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char *login = WMSuggestAccountName(cases[i].name);

		CHECK_STR(login, cases[i].login);
		CHECK(*login == 0 || WMIsValidAccountName(login));
		wfree(login);
	}
}

int main(void)
{
	RUN(testList);
	RUN(testSuggest);
	RUN(testPassword);
	RUN(testSetPicture);
	RUN(testService);
	RUN(testPicture);
	W_SetAccountsServiceRoot(NULL, NULL);
	return testsDone();
}
