/*
 * test_wutil.c -- arrays, hash tables, data, strings, notifications, timers
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <fcntl.h>
#include <sys/wait.h>
#include <WINGs/WUtil.h>

#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#include "test.h"

static int compareInts(const void *a, const void *b)
{
	intptr_t x = *(const intptr_t *)a, y = *(const intptr_t *)b;

	return (x > y) - (x < y);
}

static int freed;

static void countFree(void *p)
{
	(void)p;
	freed++;
}

static void testArray(void)
{
	WMArray *a = WMCreateArray(2);
	WMArray *sub;
	void *item;
	WMArrayIterator i;
	intptr_t sum = 0;
	int k;

	for (k = 0; k < 100; k++)
		WMAddToArray(a, (void *)(intptr_t)(99 - k));
	CHECK_INT(WMGetArrayItemCount(a), 100);
	CHECK_INT((intptr_t)WMGetFromArray(a, 0), 99);
	WMSortArray(a, compareInts);
	CHECK_INT((intptr_t)WMGetFromArray(a, 0), 0);
	CHECK_INT((intptr_t)WMGetFromArray(a, 99), 99);
	WMInsertInArray(a, 5, (void *)(intptr_t)1000);
	CHECK_INT((intptr_t)WMGetFromArray(a, 5), 1000);
	CHECK_INT(WMFindInArray(a, NULL, (void *)(intptr_t)1000), 5);
	CHECK_INT(WMRemoveFromArray(a, (void *)(intptr_t)1000), 1);
	CHECK_INT(WMFindInArray(a, NULL, (void *)(intptr_t)1000), WM_NOTFOUND);
	WM_ITERATE_ARRAY(a, item, i) {
		sum += (intptr_t)item;
	}
	CHECK_INT(sum, 4950);
	sub = WMGetSubarrayWithRange(a, wmkrange(10, 5));
	CHECK_INT(WMGetArrayItemCount(sub), 5);
	CHECK_INT((intptr_t)WMGetFromArray(sub, 0), 10);
	WMFreeArray(sub);
	CHECK(WMGetFromArray(a, 1000) == NULL);
	CHECK_INT((intptr_t)WMPopFromArray(a), 99);
	WMFreeArray(a);

	freed = 0;
	a = WMCreateArrayWithDestructor(0, countFree);
	WMAddToArray(a, &freed);
	WMAddToArray(a, &freed);
	WMDeleteFromArray(a, 0);
	CHECK_INT(freed, 1);
	WMFreeArray(a);
	CHECK_INT(freed, 2);
}

static int compareFirstChar(const void *a, const void *b)
{
	return (**(const char *const *)a) - (**(const char *const *)b);
}

static void testStableSort(void)
{
	static const char *items[] = { "b1", "a1", "b2", "a2", "b3" };
	WMArray *a = WMCreateArray(0);
	size_t k;

	for (k = 0; k < 5; k++)
		WMAddToArray(a, (void *)items[k]);
	WMSortArray(a, compareFirstChar);
	CHECK_STR(WMGetFromArray(a, 0), "a1");
	CHECK_STR(WMGetFromArray(a, 1), "a2");
	CHECK_STR(WMGetFromArray(a, 2), "b1");
	CHECK_STR(WMGetFromArray(a, 3), "b2");
	CHECK_STR(WMGetFromArray(a, 4), "b3");
	WMFreeArray(a);
}

static void testHashTable(void)
{
	WMHashTable *t = WMCreateHashTable(WMStringHashCallbacks);
	WMHashEnumerator e;
	char key[16];
	void *k, *v;
	int i, n = 0;

	for (i = 0; i < 1000; i++) {
		snprintf(key, sizeof(key), "key%d", i);
		WMHashInsert(t, key, (void *)(intptr_t)(i + 1));
	}
	CHECK_INT(WMCountHashTable(t), 1000);
	CHECK_INT((intptr_t)WMHashGet(t, "key500"), 501);
	CHECK(WMHashGet(t, "nokey") == NULL);
	WMHashRemove(t, "key500");
	CHECK(WMHashGet(t, "key500") == NULL);
	CHECK_INT(WMCountHashTable(t), 999);
	e = WMEnumerateHashTable(t);
	while (WMNextHashEnumeratorItemAndKey(&e, &v, &k))
		n++;
	CHECK_INT(n, 999);
	CHECK((intptr_t)WMHashInsert(t, "key1", (void *)(intptr_t)7) == 2);
	CHECK_INT((intptr_t)WMHashGet(t, "key1"), 7);
	WMFreeHashTable(t);

	t = WMCreateHashTable(WMIntHashCallbacks);
	WMHashInsert(t, (void *)(intptr_t)42, "answer");
	CHECK_STR(WMHashGet(t, (void *)(intptr_t)42), "answer");
	WMFreeHashTable(t);
}

static void testData(void)
{
	WMData *d = WMCreateDataWithCapacity(1), *sub;
	char buf[16];

	WMAppendDataBytes(d, "hello", 5);
	WMAppendDataBytes(d, " world", 6);
	CHECK_INT(WMGetDataLength(d), 11);
	sub = WMGetSubdataWithRange(d, wmkrange(6, 5));
	WMGetDataBytes(sub, buf);
	buf[5] = 0;
	CHECK_STR(buf, "world");
	CHECK(!WMIsDataEqualToData(d, sub));
	WMSetData(sub, d);
	CHECK(WMIsDataEqualToData(d, sub));
	WMSetDataLength(d, 20);
	CHECK_INT(((const char *)WMDataBytes(d))[19], 0);
	WMReleaseData(sub);
	WMReleaseData(d);
}

static void testStrings(void)
{
	char *s, **argv;
	int argc;
	char cmd[] = "prog 'one two' \"three \\\"x\\\"\" four\\ five";
	char enc[4];
	unsigned cp;

	s = wstrconcat("abc", "def");
	CHECK_STR(s, "abcdef");
	s = wstrappend(s, "ghi");
	CHECK_STR(s, "abcdefghi");
	wfree(s);
	s = wtrimspace("  \t spaced out \n");
	CHECK_STR(s, "spaced out");
	wfree(s);
	s = wstrprintf("%d-%s", 42, "x");
	CHECK_STR(s, "42-x");
	wfree(s);

	wtokensplit(cmd, &argv, &argc);
	CHECK_INT(argc, 4);
	CHECK_STR(argv[1], "one two");
	CHECK_STR(argv[2], "three \"x\"");
	CHECK_STR(argv[3], "four five");
	s = wtokenjoin(argv, argc);
	CHECK_STR(s, "prog 'one two' 'three \"x\"' 'four five'");
	wfree(s);
	wtokenfree(argv, argc);

	CHECK_INT(wutf8_length("ação"), 4);
	{
		/* bytes that are no character as U+FFFD, the rest (and a U+FFFD written) as it was */
		char *v = wutf8_valid("a\xff" "b\xc3" "c\xc3\xa7\xef\xbf\xbd\xed\xa0\x80");

		CHECK_STR(v, "a\xef\xbf\xbd" "b\xef\xbf\xbd" "c\xc3\xa7\xef\xbf\xbd\xef\xbf\xbd");
		wfree(v);
	}
	CHECK_INT(wutf8_decode("\xc3\xa7", 2, &cp), 2);
	CHECK_INT(cp, 0xe7);
	CHECK_INT(wutf8_encode(0x20ac, enc), 3);
	CHECK(memcmp(enc, "\xe2\x82\xac", 3) == 0);
	CHECK_INT(wutf8_prev("a\xc3\xa7", 3), 2);
	/* grapheme clusters: e + combining acute, a flag, an emoji joined by ZWJ, a Hangul
	 * syllable of jamo, a Devanagari conjunct, CR LF, and plain letters around */
	{
		static const char *const clusters[] = {
			"e\xcc\x81", "\xf0\x9f\x87\xa7\xf0\x9f\x87\xb7",
			"\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb", "\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8",
			"\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\xb7", "\r\n", "a", "\xc3\xa7"
		};
		char all[128] = "";
		size_t at = 0, len;
		int i, n = (int)(sizeof(clusters) / sizeof(clusters[0]));

		for (i = 0; i < n; i++)
			strcat(all, clusters[i]);
		len = strlen(all);
		for (i = 0; i < n; i++) {
			CHECK_INT(wutf8_next_grapheme(all + at, len - at), (int)strlen(clusters[i]));
			at += strlen(clusters[i]);
		}
		for (i = n - 1; i >= 0; i--) {
			CHECK_INT(wutf8_prev_grapheme(all, at), (int)strlen(clusters[i]));
			at -= strlen(clusters[i]);
		}
		/* two flags are two clusters: the indicators pair up from the start */
		CHECK_INT(wutf8_next_grapheme("\xf0\x9f\x87\xa7\xf0\x9f\x87\xb7\xf0\x9f\x87\xb5\xf0\x9f\x87\xb9", 16), 8);
		CHECK_INT(wutf8_prev_grapheme("\xf0\x9f\x87\xa7\xf0\x9f\x87\xb7\xf0\x9f\x87\xb5\xf0\x9f\x87\xb9", 16), 8);
	}
	CHECK_INT(wutf8_decode("\xc0\xaf", 2, &cp), 2);	/* overlong */
	CHECK_INT(cp, 0xFFFD);
}

static void testPaths(void)
{
	char *s;

	setenv("HOME", "/home/tester", 1);
	setenv("WINGS_TEST_VAR", "value", 1);
	unsetenv("XDG_CONFIG_HOME");
	s = wexpandpath("~/x/$WINGS_TEST_VAR/$(WINGS_TEST_VAR)");
	CHECK_STR(s, "/home/tester/x/value/value");
	wfree(s);

	wsetconfigsubdir("waymaker");
	CHECK_STR(wuserconfigpath(), "/home/tester/.config/waymaker");
	s = wdefaultspathfordomain("WindowMaker");
	CHECK_STR(s, "/home/tester/.config/waymaker/WindowMaker");
	wfree(s);
	setenv("XDG_CONFIG_HOME", "/tmp/xdgconf", 1);
	wsetconfigsubdir(NULL);
	CHECK_STR(wuserconfigpath(), "/tmp/xdgconf/waymaker");
	setenv("XDG_CONFIG_HOME", "relative/ignored", 1);
	wsetconfigsubdir(NULL);
	CHECK_STR(wuserconfigpath(), "/home/tester/.config/waymaker");
	unsetenv("XDG_DATA_HOME");
	CHECK_STR(wuserdatapath(), "/home/tester/.local/share/waymaker");
	unsetenv("XDG_CONFIG_DIRS");
	CHECK_STR(wsystemconfigpath(), "/etc/xdg/waymaker");

	s = wfindfile("/nonexistent:/bin:/usr/bin", "sh");
	CHECK(s != NULL);
	wfree(s);
	CHECK(wfindfile("/nonexistent", "sh") == NULL);
}

static int notified;
static void *notifiedObject;

static void observer(void *self, WMNotification *n)
{
	(void)self;
	notified++;
	notifiedObject = WMGetNotificationObject(n);
}

static void removingObserver(void *self, WMNotification *n)
{
	(void)n;
	WMRemoveNotificationObserver(self);
	notified += 10;
}

static void testNotifications(void)
{
	int a, b, token;
	WMNotificationQueue *q = WMGetDefaultNotificationQueue();

	notified = 0;
	WMAddNotificationObserver(observer, &token, "Changed", &a);
	WMPostNotificationName("Changed", &b, NULL);
	CHECK_INT(notified, 0);
	WMPostNotificationName("Changed", &a, NULL);
	CHECK_INT(notified, 1);
	CHECK(notifiedObject == &a);
	WMPostNotificationName("Other", &a, NULL);
	CHECK_INT(notified, 1);
	WMRemoveNotificationObserver(&token);
	WMPostNotificationName("Changed", &a, NULL);
	CHECK_INT(notified, 1);

	/* an observer may remove itself while being notified */
	notified = 0;
	WMAddNotificationObserver(removingObserver, &token, "Once", NULL);
	WMPostNotificationName("Once", NULL, NULL);
	WMPostNotificationName("Once", NULL, NULL);
	CHECK_INT(notified, 10);

	/* queued notifications coalesce and post when idle */
	notified = 0;
	WMAddNotificationObserver(observer, &token, "Queued", NULL);
	WMEnqueueNotification(q, WMCreateNotification("Queued", &a, NULL), WMPostWhenIdle);
	WMEnqueueNotification(q, WMCreateNotification("Queued", &a, NULL), WMPostWhenIdle);
	CHECK_INT(notified, 0);
	WHandleEvents(10);
	CHECK_INT(notified, 1);
	WMRemoveNotificationObserver(&token);
}

static int fired;

static void onTimer(void *data)
{
	(void)data;
	fired++;
}

static void deleteSelf(void *data)
{
	fired += 100;
	WMDeleteTimerHandler(*(WMHandlerID *)data);
}

static void onInput(int fd, int mask, void *data)
{
	char c;

	(void)data;
	if (mask & WIReadMask) {
		if (read(fd, &c, 1) == 1)
			fired += 1000;
	}
}

static void testTimers(void)
{
	WMHandlerID id, persistent;
	int fds[2];
	long start;

	fired = 0;
	WMAddTimerHandler(20, onTimer, NULL);
	id = WMAddTimerHandler(10, onTimer, NULL);
	WMDeleteTimerHandler(id);
	start = wgetmilliseconds();
	while (fired == 0 && wgetmilliseconds() - start < 1000)
		WHandleEvents(-1);
	CHECK_INT(fired, 1);
	CHECK(wgetmilliseconds() - start >= 15);

	fired = 0;
	persistent = WMAddPersistentTimerHandler(5, deleteSelf, &persistent);
	start = wgetmilliseconds();
	while (wgetmilliseconds() - start < 50)
		WHandleEvents(5);
	CHECK_INT(fired, 100);

	fired = 0;
	WMAddIdleHandler(onTimer, NULL);
	WHandleEvents(10);
	CHECK_INT(fired, 1);
	WHandleEvents(0);
	CHECK_INT(fired, 1);

	fired = 0;
	CHECK(pipe(fds) == 0);
	id = WMAddInputHandler(fds[0], WIReadMask, onInput, NULL);
	CHECK(write(fds[1], "x", 1) == 1);
	WHandleEvents(100);
	CHECK_INT(fired, 1000);
	WMDeleteInputHandler(id);
	close(fds[0]);
	close(fds[1]);
}

/* the texts in a language: its catalog, the same language of another country, English as it is */
static void testTranslations(void)
{
	static const char *const mine[] = { "Hello", "Ol\xc3\xa1" };
	static const WMCatalog catalogs[] = { { "pt_BR", 1, mine }, { NULL, 0, NULL } };

	WMAddCatalogs(catalogs);
	WMSetLanguage("pt_BR.UTF-8");
	CHECK_STR(WMGetLanguage(), "pt_BR");
	CHECK_STR(_("Hello"), "Ol\xc3\xa1");
	CHECK_STR(_("Cancel"), "Cancelar");	/* libwings' own */
	CHECK_STR(_("Not translated"), "Not translated");
	WMSetLanguage("pt_PT");
	CHECK_STR(_("Hello"), "Ol\xc3\xa1");
	WMSetLanguage("de_DE.UTF-8");
	CHECK_STR(_("Cancel"), "Abbrechen");
	CHECK_STR(_("Hello"), "Hello");
	WMSetLanguage("en_US.UTF-8");
	CHECK_STR(WMGetLanguage(), "");
	CHECK_STR(_("Cancel"), "Cancel");
	WMSetLanguage("C");
	CHECK_STR(_("Cancel"), "Cancel");
}

static void testFileURIs(void)
{
	char *s;

	s = wfileuri("/home/a b/ção%.txt");
	CHECK_STR(s, "file:///home/a%20b/%C3%A7%C3%A3o%25.txt");
	wfree(s);
	s = wpathfromfileuri("file:///home/a%20b/%C3%A7%C3%A3o%25.txt");
	CHECK_STR(s, "/home/a b/ção%.txt");
	wfree(s);
	s = wpathfromfileuri("file://localhost/tmp/x");	/* a host: this computer */
	CHECK_STR(s, "/tmp/x");
	wfree(s);
	s = wpathfromfileuri("file://");
	CHECK_STR(s, "/");
	wfree(s);
	CHECK(wpathfromfileuri("https://example.org/x") == NULL);
	CHECK(wpathfromfileuri("/tmp/x") == NULL);
}

static void testXDGDirs(void)
{
	char root[] = "/tmp/wutil-xdg-XXXXXX", path[256], *s;
	WMArray *dirs;
	FILE *f;

	if (mkdtemp(root) == NULL)
		return;
	setenv("XDG_DATA_HOME", "/h/data", 1);
	setenv("XDG_DATA_DIRS", "/a:relative:/b:", 1);	/* a value not absolute is left out */
	dirs = wxdgsearchpath(WXDGData, "icons");
	CHECK_INT((int)WMGetArrayItemCount(dirs), 3);
	CHECK_STR(WMGetFromArray(dirs, 0), "/h/data/icons");
	CHECK_STR(WMGetFromArray(dirs, 1), "/a/icons");
	CHECK_STR(WMGetFromArray(dirs, 2), "/b/icons");
	WMFreeArray(dirs);
	/* unset or not absolute: the defaults */
	setenv("XDG_CONFIG_HOME", "relative", 1);
	unsetenv("XDG_CONFIG_DIRS");
	setenv("HOME", "/home/x", 1);
	dirs = wxdgsearchpath(WXDGConfig, NULL);
	CHECK_INT((int)WMGetArrayItemCount(dirs), 2);
	s = wstrconcat(wgethomedir(), "/.config");
	CHECK_STR(WMGetFromArray(dirs, 0), s);
	wfree(s);
	CHECK_STR(WMGetFromArray(dirs, 1), "/etc/xdg");
	WMFreeArray(dirs);
	s = wxdguserdir(WXDGData, "Trash");
	CHECK_STR(s, "/h/data/Trash");
	wfree(s);
	/* the state: the user's folder only */
	setenv("XDG_STATE_HOME", "/h/state", 1);
	dirs = wxdgsearchpath(WXDGState, "app");
	CHECK_INT((int)WMGetArrayItemCount(dirs), 1);
	CHECK_STR(WMGetFromArray(dirs, 0), "/h/state/app");
	WMFreeArray(dirs);
	unsetenv("XDG_STATE_HOME");
	s = wxdguserdir(WXDGState, NULL);
	{
		char *want = wstrconcat(wgethomedir(), "/.local/state");

		CHECK_STR(s, want);
		wfree(want);
	}
	wfree(s);
	/* the first readable one, the user's first */
	snprintf(path, sizeof(path), "%s/sys/app", root);
	wmkdirhier(path);
	snprintf(path, sizeof(path), "%s/sys/app/file", root);
	f = fopen(path, "w");
	if (f)
		fclose(f);
	snprintf(path, sizeof(path), "%s/home", root);
	setenv("XDG_DATA_HOME", path, 1);
	snprintf(path, sizeof(path), "%s/sys", root);
	setenv("XDG_DATA_DIRS", path, 1);
	s = wxdgfindfile(WXDGData, "app/file");
	snprintf(path, sizeof(path), "%s/sys/app/file", root);
	CHECK_STR(s, path);
	wfree(s);
	CHECK(wxdgfindfile(WXDGData, "app/none") == NULL);
	/* what the test made, one by one */
	unlink(path);
	snprintf(path, sizeof(path), "%s/sys/app", root);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/sys", root);
	rmdir(path);
	rmdir(root);
}

/* a child keeps the standard descriptors and the one asked, whatever their number */
static void testCloseInherited(void)
{
	int fds[400], n = 0, i, status = -1, keep;
	pid_t pid;

	while (n < 400 && (fds[n] = open("/dev/null", O_RDONLY)) >= 0)
		n++;
	CHECK(n > 300);
	keep = fds[n / 2];
	pid = fork();
	if (pid == 0) {
		int wrong = 0;

		wcloseinherited(keep);
		for (i = 0; i < n; i++)
			wrong += (fcntl(fds[i], F_GETFD) >= 0) != (fds[i] == keep);
		_exit(wrong ? 1 : 0);
	}
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	for (i = 0; i < n; i++)
		close(fds[i]);
}

int main(void)
{
	RUN(testCloseInherited);
	RUN(testTranslations);
	RUN(testArray);
	RUN(testStableSort);
	RUN(testHashTable);
	RUN(testData);
	RUN(testStrings);
	RUN(testPaths);
	RUN(testFileURIs);
	RUN(testXDGDirs);
	RUN(testNotifications);
	RUN(testTimers);
	return testsDone();
}
