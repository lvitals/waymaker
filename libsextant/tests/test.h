/*
 * test.h -- minimal unit test support for libwings
 *
 * Each test program defines test functions and lists them in main():
 *
 *   static void testSomething(void) { CHECK(1 + 1 == 2); }
 *   int main(void) { RUN(testSomething); return testsDone(); }
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_TEST_H
#define WINGS_TEST_H

#include <stdio.h>
#include <string.h>

static int testsRun, testsFailed, checksFailed;
static const char *currentTest;
static int currentFailed;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "  %s:%d: %s: CHECK(%s) failed\n", __FILE__, __LINE__, \
				currentTest, #cond); \
			checksFailed++; \
			currentFailed = 1; \
		} \
	} while (0)

#define CHECK_INT(a, b) \
	do { \
		long va_ = (long)(a), vb_ = (long)(b); \
		if (va_ != vb_) { \
			fprintf(stderr, "  %s:%d: %s: %s == %ld, expected %s == %ld\n", __FILE__, \
				__LINE__, currentTest, #a, va_, #b, vb_); \
			checksFailed++; \
			currentFailed = 1; \
		} \
	} while (0)

#define CHECK_STR(a, b) \
	do { \
		const char *sa_ = (a), *sb_ = (b); \
		if ((sa_ == NULL) != (sb_ == NULL) || (sa_ && strcmp(sa_, sb_) != 0)) { \
			fprintf(stderr, "  %s:%d: %s: %s == \"%s\", expected \"%s\"\n", __FILE__, \
				__LINE__, currentTest, #a, sa_ ? sa_ : "(null)", sb_ ? sb_ : "(null)"); \
			checksFailed++; \
			currentFailed = 1; \
		} \
	} while (0)

#define RUN(fn) \
	do { \
		currentTest = #fn; \
		currentFailed = 0; \
		testsRun++; \
		fn(); \
		if (currentFailed) \
			testsFailed++; \
	} while (0)

#define testsDone() testsDoneIn(__FILE__)

static inline int testsDoneIn(const char *file)
{
	printf("%-28s %3d tests, %d failed\n", file, testsRun, testsFailed);
	return testsFailed ? 1 : 0;
}

#endif
