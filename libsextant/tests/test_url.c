/*
 * test_url.c -- URL references resolved (url.c) by the examples of
 * RFC 3986, 5.4, and data: URLs read as the Fetch Standard reads them
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "urlP.h"

#include <stdlib.h>
#include <string.h>
#include <string.h>

static void checkResolved(const char *base, const char *reference, const char *expected)
{
	char *url = W_ResolveURL(base, reference);

	CHECK_STR(url, expected);
	free(url);
}

/* RFC 3986, 5.4.1 and 5.4.2, against its base */
static void testRFCExamples(void)
{
	static const char *const examples[][2] = {
		/* normal */
		{ "g:h", "g:h" }, { "g", "http://a/b/c/g" }, { "./g", "http://a/b/c/g" }, { "g/", "http://a/b/c/g/" },
		{ "/g", "http://a/g" }, { "//g", "http://g" }, { "?y", "http://a/b/c/d;p?y" },
		{ "g?y", "http://a/b/c/g?y" }, { "#s", "http://a/b/c/d;p?q#s" }, { "g#s", "http://a/b/c/g#s" },
		{ "g?y#s", "http://a/b/c/g?y#s" }, { ";x", "http://a/b/c/;x" }, { "g;x", "http://a/b/c/g;x" },
		{ "g;x?y#s", "http://a/b/c/g;x?y#s" }, { "", "http://a/b/c/d;p?q" }, { ".", "http://a/b/c/" },
		{ "./", "http://a/b/c/" }, { "..", "http://a/b/" }, { "../", "http://a/b/" }, { "../g", "http://a/b/g" },
		{ "../..", "http://a/" }, { "../../", "http://a/" }, { "../../g", "http://a/g" },
		/* abnormal */
		{ "../../../g", "http://a/g" }, { "../../../../g", "http://a/g" }, { "/./g", "http://a/g" },
		{ "/../g", "http://a/g" }, { "g.", "http://a/b/c/g." }, { ".g", "http://a/b/c/.g" },
		{ "g..", "http://a/b/c/g.." }, { "..g", "http://a/b/c/..g" }, { "./../g", "http://a/b/g" },
		{ "./g/.", "http://a/b/c/g/" }, { "g/./h", "http://a/b/c/g/h" }, { "g/../h", "http://a/b/c/h" },
		{ "g;x=1/./y", "http://a/b/c/g;x=1/y" }, { "g;x=1/../y", "http://a/b/c/y" },
		{ "g?y/./x", "http://a/b/c/g?y/./x" }, { "g?y/../x", "http://a/b/c/g?y/../x" },
		{ "g#s/./x", "http://a/b/c/g#s/./x" }, { "g#s/../x", "http://a/b/c/g#s/../x" },
		{ "http:g", "http:g" },
	};

	for (size_t i = 0; i < sizeof(examples) / sizeof(examples[0]); i++)
		checkResolved("http://a/b/c/d;p?q", examples[i][0], examples[i][1]);
}

static void testCleanUp(void)
{
	/* white space around trimmed, tabs and line breaks dropped, backslashes as slashes in special schemes */
	checkResolved("http://a/b/c", "  im\tg/x\n.png ", "http://a/b/img/x.png");
	checkResolved("http://a/b/c", "..\\d\\e.png", "http://a/d/e.png");
	checkResolved("file:///home/u/book/index.html", "images/cover.jpg", "file:///home/u/book/images/cover.jpg");
	checkResolved("file:///home/u/book/text/ch1.xhtml", "../images/a.png", "file:///home/u/book/images/a.png");
	/* an absolute reference keeps its own scheme */
	checkResolved("http://a/b", "data:image/png;base64,AAAA", "data:image/png;base64,AAAA");
	/* no base: only cleaned up */
	checkResolved(NULL, " a/../b.png", "a/../b.png");
	CHECK(W_URLIsAbsolute("HTTPS://x"));
	CHECK(!W_URLIsAbsolute("a/b:c"));
	CHECK(!W_URLIsAbsolute("/c:d"));
}

static void testDataURLs(void)
{
	size_t size;
	char *type;
	unsigned char *data;

	data = W_ReadDataURL("data:,Hello%2C%20World%21", &size, &type);
	CHECK(data != NULL);
	CHECK_INT((int)size, 13);
	CHECK(data && memcmp(data, "Hello, World!", 13) == 0);
	CHECK_STR(type, "text/plain;charset=US-ASCII");
	free(data);
	free(type);

	data = W_ReadDataURL("data:image/png ; base64 ,SGVs bG8=", &size, &type);
	CHECK(data != NULL);
	CHECK_INT((int)size, 5);
	CHECK(data && memcmp(data, "Hello", 5) == 0);
	CHECK_STR(type, "image/png");
	free(data);
	free(type);

	/* without padding, and percent-encoded base64 */
	data = W_ReadDataURL("DATA:text/plain;base64,SGk%3D", &size, NULL);
	CHECK(data && size == 2 && memcmp(data, "Hi", 2) == 0);
	free(data);
	data = W_ReadDataURL("data:;base64,SGk", &size, NULL);
	CHECK(data && size == 2 && memcmp(data, "Hi", 2) == 0);
	free(data);
	/* not valid base64, no comma, not data: */
	CHECK(W_ReadDataURL("data:;base64,S", &size, NULL) == NULL);
	CHECK(W_ReadDataURL("data:;base64,S*Gk", &size, NULL) == NULL);
	CHECK(W_ReadDataURL("data:text/plain", &size, NULL) == NULL);
	CHECK(W_ReadDataURL("http://a/b", &size, NULL) == NULL);
	/* only parameters: text/plain with them */
	data = W_ReadDataURL("data:;charset=utf-8,x", &size, &type);
	CHECK_STR(type, "text/plain;charset=utf-8");
	free(data);
	free(type);
}

int main(void)
{
	RUN(testRFCExamples);
	RUN(testCleanUp);
	RUN(testDataURLs);
	return testsDone();
}
