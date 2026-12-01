/*
 * test_bidi.c -- text from right to left (bidi.c, UAX #9)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "testui.h"
#include "WINGsP.h"
#include "bidi.h"

#include <string.h>

/* the line as drawn, left to right, in UTF-8 */
static const char *visual(const char *text, int base)
{
	static char out[512];
	W_BidiLine line;
	size_t n = 0;
	int k;

	W_BidiLayout(text, -1, base, &line);
	for (k = 0; k < line.count && n + 5 < sizeof(out); k++)
		n += (size_t)wutf8_encode(line.cp[k], out + n);
	out[n] = 0;
	W_BidiFree(&line);
	return out;
}

static void testClasses(void)
{
	CHECK_INT(W_BidiClassOf('a'), W_BIDI_L);
	CHECK_INT(W_BidiClassOf(0x05D0), W_BIDI_R);	/* alef */
	CHECK_INT(W_BidiClassOf(0x0627), W_BIDI_AL);	/* Arabic alef */
	CHECK_INT(W_BidiClassOf('7'), W_BIDI_EN);
	CHECK_INT(W_BidiClassOf(0x0663), W_BIDI_AN);
	CHECK_INT(W_BidiClassOf(' '), W_BIDI_WS);
	CHECK_INT(W_BidiClassOf('('), W_BIDI_ON);
	CHECK_INT(W_BidiClassOf(0x05B4), W_BIDI_NSM);	/* hiriq */
	CHECK_INT(W_BidiClassOf(0x2067), W_BIDI_RLI);
	CHECK(!W_BidiNeeded("Hello, world (1.0)", -1));
	CHECK(W_BidiNeeded("Hello \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", -1));
}

/* שלום, "shalom": ש ל ו ם */
#define SHALOM "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"
#define SHALOM_VISUAL "\xd7\x9d\xd7\x95\xd7\x9c\xd7\xa9"

static void testOrder(void)
{
	CHECK_STR(visual("abc", -1), "abc");
	CHECK_STR(visual(SHALOM, -1), SHALOM_VISUAL);
	/* Hebrew inside a left to right line */
	CHECK_STR(visual("Hello " SHALOM "!", -1), "Hello " SHALOM_VISUAL "!");
	/* numbers inside Hebrew keep their order */
	CHECK_STR(visual(SHALOM " 123 " SHALOM, -1), SHALOM_VISUAL " 123 " SHALOM_VISUAL);
	CHECK_STR(visual(SHALOM " 1.5%", -1), "1.5% " SHALOM_VISUAL);
	/* a Latin word in a right to left line, the full stop at its end on the left */
	CHECK_STR(visual(SHALOM " abc.", -1), ".abc " SHALOM_VISUAL);
	/* brackets mirrored: (שלום) reads with its brackets the right way round */
	CHECK_STR(visual("(" SHALOM ")", -1), "(" SHALOM_VISUAL ")");
	/* a forced direction: the same letters from left to right in an RTL paragraph */
	CHECK_STR(visual("abc def", 1), "abc def");
	CHECK_STR(visual("\xe2\x80\xaeHello\xe2\x80\xac", 0), "olleH");	/* RLO ... PDF */
	CHECK_STR(visual("a\xe2\x80\x8f" "b", 0), "ab");	/* RLM: not drawn */
	CHECK_INT(W_BidiParagraphLevel("123 " SHALOM, -1), 1);
	CHECK_INT(W_BidiParagraphLevel("abc " SHALOM, -1), 0);
}

/* the caret: after the last letter typed, at the left of a right to left word */
static void testCaret(void)
{
	WMFont *font = WMCreateFont(tScreen, "FreeSans:pixelsize=14");
	int w = WMWidthOfString(font, SHALOM, -1), len = (int)strlen(SHALOM);

	CHECK_INT(W_BidiCaretX(font, SHALOM, len, 0), w);	/* before shin: at the right */
	CHECK_INT(W_BidiCaretX(font, SHALOM, len, len), 0);	/* after final mem: at the left */
	CHECK_INT(W_BidiCaretX(font, "abc", 3, 3), WMWidthOfString(font, "abc", 3));
	CHECK_INT(W_BidiOffsetAtX(font, SHALOM, len, w + 5), 0);
	CHECK_INT(W_BidiOffsetAtX(font, SHALOM, len, -5), len);
	WMReleaseFont(font);
}

int main(void)
{
	tOpenScreen();
	RUN(testClasses);
	RUN(testOrder);
	RUN(testCaret);
	tCloseScreen();
	return testsDone();
}
