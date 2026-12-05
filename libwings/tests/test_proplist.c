/*
 * test_proplist.c -- property list parsing, writing and user defaults
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WUtil.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "test.h"

/* A trimmed WindowMaker defaults file, in the original syntax. */
static const char *sampleDefaults =
	"// comment\n"
	"{\n"
	"  FocusMode = manual;\n"
	"  IconPosition = blh;\n"
	"  WorkspaceBack = (solid, \"rgb:50/50/75\");\n"
	"  FTitleBack = (hgradient, \"#5a5a8c\", black);\n"
	"  /* block comment */\n"
	"  WindowTitleFont = \"Sans:bold:pixelsize=12\";\n"
	"  Data = <0001 02ff>;\n"
	"  Empty = ();\n"
	"  Nested = {A = (1, 2, {B = \"\\U00e7\\n\";}); };\n"
	"}\n";

static void testParse(void)
{
	WMPropList *pl = WMCreatePropListFromDescription(sampleDefaults), *v, *key;

	CHECK(pl != NULL);
	if (pl == NULL)
		return;
	CHECK(WMIsPLDictionary(pl));
	CHECK_INT(WMGetPropListItemCount(pl), 8);

	key = WMCreatePLString("focusmode");	/* case-insensitive keys */
	v = WMGetFromPLDictionary(pl, key);
	CHECK_STR(WMGetFromPLString(v), "manual");
	WMReleasePropList(key);

	key = WMCreatePLString("FTitleBack");
	v = WMGetFromPLDictionary(pl, key);
	CHECK(WMIsPLArray(v));
	CHECK_INT(WMGetPropListItemCount(v), 3);
	CHECK_STR(WMGetFromPLString(WMGetFromPLArray(v, 1)), "#5a5a8c");
	WMReleasePropList(key);

	key = WMCreatePLString("Data");
	v = WMGetFromPLDictionary(pl, key);
	CHECK(WMIsPLData(v));
	CHECK_INT(WMGetPLDataLength(v), 4);
	CHECK_INT(WMGetPLDataBytes(v)[3], 0xff);
	WMReleasePropList(key);

	key = WMCreatePLString("Nested");
	v = WMGetFromPLDictionary(pl, key);
	WMReleasePropList(key);
	key = WMCreatePLString("A");
	v = WMGetFromPLArray(WMGetFromPLDictionary(v, key), 2);
	WMReleasePropList(key);
	key = WMCreatePLString("B");
	CHECK_STR(WMGetFromPLString(WMGetFromPLDictionary(v, key)), "\xc3\xa7\n");
	WMReleasePropList(key);

	WMReleasePropList(pl);
}

static void quiet(int level, const char *msg)
{
	(void)level;
	(void)msg;
}

static void testSyntaxErrors(void)
{
	static const char *bad[] = {
		"{ a = b }}", "(a, b", "{ a = ; }", "\"unterminated", "<0g>", "{ (x) = y; }", "a b"
	};
	size_t i;
	wmessage_hook *old = wsetmessagehook(quiet);

	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		WMPropList *pl = WMCreatePropListFromDescription(bad[i]);

		CHECK(pl == NULL);
		if (pl)
			WMReleasePropList(pl);
	}
	wsetmessagehook(old);
}

static void testRoundTrip(void)
{
	WMPropList *pl = WMCreatePropListFromDescription(sampleDefaults), *again;
	char *desc, *flat;

	desc = WMGetPropListDescription(pl, True);
	again = WMCreatePropListFromDescription(desc);
	CHECK(again != NULL);
	CHECK(WMIsPropListEqualTo(pl, again));
	flat = WMGetPropListDescription(pl, False);
	CHECK(strstr(flat, "WorkspaceBack = (solid, \"rgb:50/50/75\");") != NULL);
	CHECK(strstr(flat, "Data = <000102ff>;") != NULL);
	CHECK(strstr(flat, "Empty = ();") != NULL);
	/* order is preserved */
	CHECK(strstr(flat, "FocusMode") < strstr(flat, "IconPosition"));
	wfree(desc);
	wfree(flat);
	WMReleasePropList(again);
	WMReleasePropList(pl);
}

static void testBuildAndMerge(void)
{
	WMPropList *k1 = WMCreatePLString("k1"), *v1 = WMCreatePLString("v1");
	WMPropList *a = WMCreatePLDictionary(k1, v1, NULL);
	WMPropList *b, *arr, *k, *copy;

	/* the dictionary retains its keys and values */
	WMReleasePropList(k1);
	WMReleasePropList(v1);
	b = WMCreatePropListFromDescription("{k2 = v2; k1 = changed; sub = {x = 1;};}");
	WMMergePLDictionaries(a, b, True);
	k = WMCreatePLString("k1");
	CHECK_STR(WMGetFromPLString(WMGetFromPLDictionary(a, k)), "changed");
	WMReleasePropList(k);
	CHECK_INT(WMGetPropListItemCount(a), 3);

	copy = WMDeepCopyPropList(a);
	CHECK(WMIsPropListEqualTo(copy, a));
	WMSubtractPLDictionaries(copy, b, True);
	CHECK_INT(WMGetPropListItemCount(copy), 0);
	WMReleasePropList(copy);

	arr = WMCreatePLArray(NULL);
	WMAddToPLArray(arr, b);
	WMInsertInPLArray(arr, 0, a);
	CHECK_INT(WMGetPropListItemCount(arr), 2);
	WMRemoveFromPLArray(arr, b);
	CHECK_INT(WMGetPropListItemCount(arr), 1);
	/* a and b have the same contents after the merge: the first equal one goes */
	CHECK(WMIsPropListEqualTo(WMGetFromPLArray(arr, 0), b));

	WMReleasePropList(arr);
	WMReleasePropList(a);
	WMReleasePropList(b);
}

static void testQuoting(void)
{
	WMPropList *s = WMCreatePLString("needs \"quotes\"\tand\\slash"), *back;
	char *d = WMGetPropListDescription(s, False);

	CHECK_STR(d, "\"needs \\\"quotes\\\"\\tand\\\\slash\"");
	back = WMCreatePropListFromDescription(d);
	CHECK_STR(WMGetFromPLString(back), WMGetFromPLString(s));
	wfree(d);
	WMReleasePropList(back);
	WMReleasePropList(s);

	s = WMCreatePLString("");
	d = WMGetPropListDescription(s, False);
	CHECK_STR(d, "\"\"");
	wfree(d);
	WMReleasePropList(s);
}

static char tmpdir[256];

static void testFiles(void)
{
	WMPropList *pl = WMCreatePropListFromDescription(sampleDefaults), *read;
	char *path;

	path = wstrprintf("%s/sub/dir/WindowMaker", tmpdir);
	CHECK(WMWritePropListToFile(pl, path));
	read = WMReadPropListFromFile(path);
	CHECK(read != NULL);
	CHECK(WMIsPropListEqualTo(pl, read));
	WMReleasePropList(read);
	WMReleasePropList(pl);
	CHECK(WMReadPropListFromFile("/nonexistent/file") == NULL);
	wfree(path);
}

static void testUserDefaults(void)
{
	WMUserDefaults *ud;
	char *path, *gpath;
	WMPropList *global;

	setenv("XDG_CONFIG_HOME", tmpdir, 1);
	path = wstrprintf("%s/etc", tmpdir);
	setenv("XDG_CONFIG_DIRS", path, 1);
	wfree(path);
	wsetconfigsubdir("waymaker");
	WMSetApplicationName("TestApp");

	/* a system wide value the user does not override */
	global = WMCreatePropListFromDescription("{SystemKey = fromSystem; Shared = system;}");
	gpath = wglobaldefaultspathfordomain("TestApp");
	CHECK(WMWritePropListToFile(global, gpath));
	WMReleasePropList(global);
	wfree(gpath);

	ud = WMGetStandardUserDefaults();
	CHECK_STR(WMGetUDStringForKey(ud, "SystemKey"), "fromSystem");
	WMSetUDStringForKey(ud, "user", "Shared");
	WMSetUDIntegerForKey(ud, 42, "Answer");
	WMSetUDBoolForKey(ud, True, "Flag");
	WMSetUDFloatForKey(ud, 1.5f, "Ratio");
	CHECK_STR(WMGetUDStringForKey(ud, "Shared"), "user");
	CHECK_INT(WMGetUDIntegerForKey(ud, "Answer"), 42);
	CHECK(WMGetUDBoolForKey(ud, "Flag"));
	CHECK(WMGetUDFloatForKey(ud, "Ratio") > 1.49f);
	WMSynchronizeUserDefaults(ud);

	path = wstrprintf("%s/waymaker/TestApp", tmpdir);
	CHECK(access(path, R_OK) == 0);
	{
		WMPropList *onDisk = WMReadPropListFromFile(path), *k = WMCreatePLString("Answer");

		CHECK(onDisk != NULL);
		CHECK_STR(WMGetFromPLString(WMGetFromPLDictionary(onDisk, k)), "42");
		WMReleasePropList(k);
		WMReleasePropList(onDisk);
	}
	wfree(path);
	WMRemoveUDObjectForKey(ud, "Answer");
	CHECK_INT(WMGetUDIntegerForKey(ud, "Answer"), 0);
	WMReleaseUserDefaults(ud);
}

/* many keys (an index kept): found by any case, in order, after removals and a subtraction */
static void testLargeDictionary(void)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL), *k, *v;
	char name[32];
	int i;

	for (i = 0; i < 200; i++) {
		snprintf(name, sizeof(name), "Key%d", i);
		k = WMCreatePLString(name);
		v = WMCreatePLString(name + 3);
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
	}
	CHECK_INT(WMGetPropListItemCount(d), 200);
	k = WMCreatePLString("KEY150");
	v = WMGetFromPLDictionary(d, k);
	CHECK(v && strcmp(WMGetFromPLString(v), "150") == 0);
	/* the same key in another case replaces its value, keeps its place */
	v = WMCreatePLString("again");
	WMPutInPLDictionary(d, k, v);
	WMReleasePropList(v);
	CHECK_INT(WMGetPropListItemCount(d), 200);
	WMReleasePropList(k);
	for (i = 0; i < 200; i += 2) {
		snprintf(name, sizeof(name), "key%d", i);
		k = WMCreatePLString(name);
		WMRemoveFromPLDictionary(d, k);
		WMReleasePropList(k);
	}
	CHECK_INT(WMGetPropListItemCount(d), 100);
	for (i = 0; i < 200; i++) {
		snprintf(name, sizeof(name), "Key%d", i);
		k = WMCreatePLString(name);
		v = WMGetFromPLDictionary(d, k);
		CHECK((v != NULL) == (i % 2 == 1));
		if (i == 151)
			CHECK(v && strcmp(WMGetFromPLString(v), "151") == 0);
		WMReleasePropList(k);
	}
	k = WMGetPLDictionaryKeys(d);
	CHECK(strcmp(WMGetFromPLString(WMGetFromPLArray(k, 0)), "Key1") == 0);
	CHECK(strcmp(WMGetFromPLString(WMGetFromPLArray(k, 99)), "Key199") == 0);
	WMReleasePropList(k);
	WMSubtractPLDictionaries(d, d, False);
	CHECK_INT(WMGetPropListItemCount(d), 0);
	k = WMCreatePLString("Key1");
	CHECK(WMGetFromPLDictionary(d, k) == NULL);
	WMReleasePropList(k);
	WMReleasePropList(d);
}

int main(void)
{
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/wings-test-%ld", (long)getpid());
	setenv("XDG_CONFIG_HOME", tmpdir, 1);
	setenv("XDG_DATA_HOME", tmpdir, 1);
	wsetconfigsubdir(NULL);

	RUN(testParse);
	RUN(testSyntaxErrors);
	RUN(testRoundTrip);
	RUN(testBuildAndMerge);
	RUN(testLargeDictionary);
	RUN(testQuoting);
	RUN(testFiles);
	RUN(testUserDefaults);

	{
		char *cmd = wstrprintf("rm -rf '%s'", tmpdir);

		if (system(cmd) != 0)
			fprintf(stderr, "could not remove %s\n", tmpdir);
		wfree(cmd);
	}
	return testsDone();
}
