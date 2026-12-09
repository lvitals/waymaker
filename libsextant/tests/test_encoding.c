/*
 * test_encoding.c -- text encodings and the prescan of HTML (encoding.c)
 *
 * The expected errors are those the Encoding Standard's decoders give
 * (its examples of how many U+FFFD a broken UTF-8 sequence makes), and
 * the prescan cases follow the HTML Standard's algorithm.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "encodingP.h"

#include <stdlib.h>
#include <string.h>

#define FFFD "\xEF\xBF\xBD"

/* bytes decoded in an encoding (by label) compare to the UTF-8 expected */
static int decodesTo(const char *label, const char *bytes, size_t size, const char *expected, size_t expectedSize)
{
	size_t length;
	char *text = W_DecodeText(W_EncodingForLabel(label, strlen(label)), (const unsigned char *)bytes, size, &length);
	int same = text && length == expectedSize && memcmp(text, expected, expectedSize) == 0;

	free(text);
	return same;
}

#define DECODES(label, bytes, expected) \
	CHECK(decodesTo(label, bytes, sizeof(bytes) - 1, expected, sizeof(expected) - 1))

static const char *nameOf(const char *label)
{
	const W_Encoding *e = W_EncodingForLabel(label, strlen(label));

	return e ? e->name : "(none)";
}

static void testLabels(void)
{
	size_t bom;

	CHECK_STR(nameOf("latin1"), "windows-1252");
	CHECK_STR(nameOf("ISO-8859-1"), "windows-1252");	/* as browsers read it */
	CHECK_STR(nameOf(" \tUTF8\n "), "UTF-8");
	CHECK_STR(nameOf("iso-8859-8-i"), "ISO-8859-8-I");
	CHECK_STR(nameOf("sjis"), "Shift_JIS");
	CHECK_STR(nameOf("ucs-2"), "UTF-16LE");
	CHECK_STR(nameOf("no-such-encoding"), "(none)");
	CHECK_STR(nameOf(""), "(none)");
	CHECK(!W_EncodingDecodes(W_EncodingForLabel("gbk", 3)));	/* named, not decoded yet */
	CHECK(W_EncodingFromBOM((const unsigned char *)"\xEF\xBB\xBFx", 4, &bom) == W_EncodingUTF8() && bom == 3);
	CHECK_STR(W_EncodingFromBOM((const unsigned char *)"\xFF\xFE", 2, &bom)->name, "UTF-16LE");
	CHECK(W_EncodingFromBOM((const unsigned char *)"<html>", 6, &bom) == NULL && bom == 0);
}

static void testUTF8(void)
{
	DECODES("utf-8", "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80", "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80");
	/* the maximal parts of what cannot be completed, one U+FFFD each */
	DECODES("utf-8", "\xF0\x80\x80", FFFD FFFD FFFD);	/* overlong: F0 needs 90 to BF next */
	DECODES("utf-8", "\xE2\x82", FFFD);			/* cut short: one */
	DECODES("utf-8", "\xE2\x82x", FFFD "x");
	DECODES("utf-8", "\xED\xA0\x80", FFFD FFFD FFFD);	/* a surrogate */
	DECODES("utf-8", "\xF4\x90\x80\x80", FFFD FFFD FFFD FFFD);	/* past U+10FFFF */
	DECODES("utf-8", "\xC0\xAF", FFFD FFFD);
	DECODES("utf-8", "\xFFok", FFFD "ok");
	CHECK(decodesTo("utf-8", "a\0b", 3, "a\0b", 3));	/* U+0000 kept */
}

static void testUTF16(void)
{
	DECODES("utf-16le", "h\0i\0", "hi");
	DECODES("utf-16be", "\0h\0i", "hi");
	DECODES("utf-16le", "\x3D\xD8\x00\xDE", "\xF0\x9F\x98\x80");	/* a surrogate pair: U+1F600 */
	DECODES("utf-16le", "\x3D\xD8x\0", FFFD "x");			/* a lead alone */
	DECODES("utf-16le", "\x00\xDEx\0", FFFD "x");			/* a trail alone */
	DECODES("utf-16le", "x\0y", "x" FFFD);				/* a byte left over */
}

static void testSingleByte(void)
{
	DECODES("windows-1252", "\x80\x81\xE9", "\xE2\x82\xAC\xC2\x81\xC3\xA9");	/* euro, a C1 control, e acute */
	DECODES("iso-8859-2", "\xB1", "\xC4\x85");					/* a with ogonek */
	DECODES("koi8-r", "\xC1", "\xD0\xB0");						/* Cyrillic a */
	DECODES("iso-8859-3", "\xA5", FFFD);						/* not in the index */
	DECODES("x-user-defined", "a\x80", "a\xEF\x9E\x80");				/* U+F780 */
	DECODES("replacement", "anything", FFFD);
	CHECK(decodesTo("replacement", "", 0, "", 0));
}

static const char *sniffed(const char *html, const char *transport, W_EncodingConfidence *confidence)
{
	return W_SniffHTMLEncoding((const unsigned char *)html, strlen(html), transport, confidence)->name;
}

static void testPrescan(void)
{
	W_EncodingConfidence how;
	char *late;

	CHECK_STR(sniffed("<!doctype html><meta charset=\"koi8-r\"><p>x", NULL, &how), "KOI8-R");
	CHECK_INT(how, W_EncodingTentative);
	CHECK_STR(sniffed("<META HTTP-EQUIV='Content-Type' CONTENT='text/html; charset=iso-8859-2'>", NULL, NULL),
		  "ISO-8859-2");
	CHECK_STR(sniffed("<meta content=\"text/html; charset=iso-8859-2\">", NULL, NULL), "windows-1252");	/* no pragma */
	CHECK_STR(sniffed("<meta charset=utf-16le>", NULL, NULL), "UTF-8");
	CHECK_STR(sniffed("<meta charset=x-user-defined>", NULL, NULL), "windows-1252");
	CHECK_STR(sniffed("<!-- <meta charset=koi8-r> --><meta charset=iso-8859-5>", NULL, NULL), "ISO-8859-5");
	CHECK_STR(sniffed("<!--><meta charset=koi8-u>", NULL, NULL), "KOI8-U");
	/* a <meta> inside a quoted attribute of another tag is not one */
	CHECK_STR(sniffed("<a title='<meta charset=koi8-r>'><meta charset=windows-1251>", NULL, NULL), "windows-1251");
	CHECK_STR(sniffed("<meta name=x charset=bogus><meta charset=iso-8859-7>", NULL, NULL), "ISO-8859-7");
	/* the transport and the BOM decide first, for certain */
	CHECK_STR(sniffed("<meta charset=koi8-r>", "utf-8", &how), "UTF-8");
	CHECK_INT(how, W_EncodingCertain);
	CHECK_STR(sniffed("\xFE\xFF<meta charset=koi8-r>", "koi8-u", &how), "UTF-16BE");
	/* past the first 1024 bytes: not seen */
	late = malloc(W_HTML_PRESCAN_BYTES + 64);
	memset(late, ' ', W_HTML_PRESCAN_BYTES);
	strcpy(late + W_HTML_PRESCAN_BYTES, "<meta charset=koi8-r>");
	CHECK_STR(sniffed(late, NULL, NULL), "windows-1252");
	free(late);
	/* nothing: the default */
	CHECK_STR(sniffed("", NULL, &how), "windows-1252");
	CHECK_INT(how, W_EncodingTentative);
}

int main(void)
{
	RUN(testLabels);
	RUN(testUTF8);
	RUN(testUTF16);
	RUN(testSingleByte);
	RUN(testPrescan);
	return testsDone();
}
