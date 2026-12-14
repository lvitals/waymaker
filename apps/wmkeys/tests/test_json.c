/*
 * test_json.c -- what the providers answer, read; base64url both ways
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "../broker.h"
#include "test.h"

#include <string.h>

static void testObjects(void)
{
	const char *text = "{\"access_token\": \"ya29.a\\\"b\", \"expires_in\": 3599, \"ok\": true, \"none\": null,"
			   " \"scope\": \"a b\", \"nested\": {\"list\": [1, \"two\", false]}, \"e\": \"caf\\u00e9 \\ud83d\\ude00\"}";
	WMPropList *j = json_parse(text, strlen(text)), *list;

	CHECK(j != NULL);
	CHECK_STR(pl_get_str(j, "access_token"), "ya29.a\"b");
	CHECK_STR(pl_get_str(j, "expires_in"), "3599");
	CHECK_STR(pl_get_str(j, "ok"), "true");
	CHECK_STR(pl_get_str(j, "scope"), "a b");
	CHECK_STR(pl_get_str(j, "e"), "caf\xc3\xa9 \xf0\x9f\x98\x80");
	list = pl_get(pl_get(j, "nested"), "list");
	CHECK(list && WMIsPLArray(list) && WMGetPropListItemCount(list) == 3);
	if (list && WMGetPropListItemCount(list) == 3)
		CHECK_STR(WMGetFromPLString(WMGetFromPLArray(list, 1)), "two");
	if (j)
		WMReleasePropList(j);
}

static void testMalformed(void)
{
	static const char *const bad[] = { "", "{", "{\"a\": }", "{\"a\" 1}", "[1, 2", "{\"a\": \"\\x\"}", "{} trailing",
					   "\"unterminated" };
	int i;

	for (i = 0; i < (int)(sizeof(bad) / sizeof(bad[0])); i++) {
		WMPropList *j = json_parse(bad[i], strlen(bad[i]));

		CHECK(j == NULL);
		if (j)
			WMReleasePropList(j);
	}
}

static void testWriting(void)
{
	WMData *out = WMCreateDataWithCapacity(32);
	char zero = 0;

	json_append_string(out, "a\"b\\c\n\x01");
	WMAppendDataBytes(out, &zero, 1);
	CHECK_STR(WMDataBytes(out), "\"a\\\"b\\\\c\\u000a\\u0001\"");
	WMReleaseData(out);
}

static void testBase64url(void)
{
	static const unsigned char bytes[] = { 0xfb, 0xff, 0xbf, 0x00, 0x10, 0x83 };
	unsigned char *back;
	size_t len;
	char *s;
	int n;

	for (n = 0; n <= (int)sizeof(bytes); n++) {
		s = base64url_encode(bytes, (size_t)n);
		CHECK(strchr(s, '+') == NULL && strchr(s, '/') == NULL && strchr(s, '=') == NULL);
		back = base64url_decode(s, &len);
		CHECK(back != NULL && len == (size_t)n && memcmp(back, bytes, (size_t)n) == 0);
		wfree(back);
		wfree(s);
	}
	s = base64url_encode((const unsigned char *)"{\"email\":\"me@example.com\"}", 26);
	CHECK_STR(s, "eyJlbWFpbCI6Im1lQGV4YW1wbGUuY29tIn0");
	wfree(s);
	CHECK(base64url_decode("a$bc", &len) == NULL);
}

int main(void)
{
	RUN(testObjects);
	RUN(testMalformed);
	RUN(testWriting);
	RUN(testBase64url);
	return testsDone();
}
