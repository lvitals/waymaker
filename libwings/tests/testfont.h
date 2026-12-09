/*
 * testfont.h -- a small CFF font built byte by byte, for the tests of
 * fonts and text
 *
 * Glyphs: 0 .notdef (500 units wide, the default width), 1 "A" (a 500 x
 * 700 square, 600 wide), 2 "acute" (a 100 square, the default width), 3
 * "Aacute" (seac of the two, 600 wide). 1000 units an em.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef TESTFONT_H
#define TESTFONT_H

#include <WINGs/WFontFile.h>

#include <string.h>

#define TEST_FONT_A 1		/* the glyph of "A" */
#define TEST_FONT_A_ADVANCE 0.6	/* ems */

/* CFF operators and number encodings (Adobe Technical Notes 5176 and 5177) */
#define OP_CHARSET 15
#define OP_CHARSTRINGS 17
#define OP_PRIVATE 18
#define OP_DEFAULT_WIDTH 20
#define OP_NOMINAL_WIDTH 21
#define OP_INT32 29
#define CS_RLINETO 5
#define CS_ENDCHAR 14
#define CS_RMOVETO 21

#define CODE_A 65		/* in StandardEncoding */
#define CODE_ACUTE 194

typedef struct {
	unsigned char data[4096];
	size_t size;
} Bytes;

static inline void put(Bytes *b, int byte)
{
	b->data[b->size++] = (unsigned char)byte;
}

static inline void putText(Bytes *b, const char *text)
{
	memcpy(b->data + b->size, text, strlen(text));
	b->size += strlen(text);
}

static inline void putBytes(Bytes *b, const Bytes *more)
{
	memcpy(b->data + b->size, more->data, more->size);
	b->size += more->size;
}

/* a DICT integer, always five bytes so offsets can be known before what they point at */
static inline void putDictInt(Bytes *b, long v)
{
	put(b, OP_INT32);
	put(b, (int)((unsigned long)v >> 24 & 0xff));
	put(b, (int)((unsigned long)v >> 16 & 0xff));
	put(b, (int)((unsigned long)v >> 8 & 0xff));
	put(b, (int)((unsigned long)v & 0xff));
}

/* a charstring number from -1131 to 1131 */
static inline void putNumber(Bytes *b, int v)
{
	if (v >= -107 && v <= 107) {
		put(b, v + 139);
	} else if (v > 0) {
		put(b, (v - 108) / 256 + 247);
		put(b, (v - 108) % 256);
	} else {
		put(b, (-v - 108) / 256 + 251);
		put(b, (-v - 108) % 256);
	}
}

/* an INDEX of count items, offsets of one byte */
static inline void putIndex(Bytes *b, const Bytes *items, int count)
{
	int offset = 1;

	put(b, 0);
	put(b, count);
	if (count == 0)
		return;
	put(b, 1);
	put(b, offset);
	for (int i = 0; i < count; i++)
		put(b, offset += (int)items[i].size);
	for (int i = 0; i < count; i++)
		putBytes(b, &items[i]);
}

/* a rectangle from the pen, w by h */
static inline void putRectangle(Bytes *cs, int w, int h)
{
	putNumber(cs, w);
	putNumber(cs, 0);
	putNumber(cs, 0);
	putNumber(cs, h);
	putNumber(cs, -w);
	putNumber(cs, 0);
	put(cs, CS_RLINETO);
}

static inline int stringId(const char *name)
{
	for (int i = 0; i < W_CFF_STANDARD_STRINGS; i++)
		if (strcmp(W_CFFStandardStrings[i], name) == 0)
			return i;
	return 0;
}

/* the test font: glyphs .notdef, A, acute, Aacute */
static inline size_t buildFont(unsigned char *out)
{
	Bytes font = { { 0 }, 0 }, name = { { 'T', 'e', 's', 't' }, 4 }, top = { { 0 }, 0 }, glyphs[4], priv = { { 0 }, 0 };
	Bytes charStrings = { { 0 }, 0 };
	const char *names[] = { "A", "acute", "Aacute" };
	size_t topAt, charsetAt, charStringsAt, privateAt;

	memset(glyphs, 0, sizeof(glyphs));
	/* .notdef: nothing, the default width */
	put(&glyphs[0], CS_ENDCHAR);
	/* A: its own width, 600, then a 500 x 700 square */
	putNumber(&glyphs[1], 600);
	putNumber(&glyphs[1], 0);
	putNumber(&glyphs[1], 0);
	put(&glyphs[1], CS_RMOVETO);
	putRectangle(&glyphs[1], 500, 700);
	put(&glyphs[1], CS_ENDCHAR);
	/* acute: the default width, a 100 x 100 square */
	putNumber(&glyphs[2], 0);
	putNumber(&glyphs[2], 0);
	put(&glyphs[2], CS_RMOVETO);
	putRectangle(&glyphs[2], 100, 100);
	put(&glyphs[2], CS_ENDCHAR);
	/* Aacute: width 600, seac with the accent at (200, 800) */
	putNumber(&glyphs[3], 600);
	putNumber(&glyphs[3], 200);
	putNumber(&glyphs[3], 800);
	putNumber(&glyphs[3], CODE_A);
	putNumber(&glyphs[3], CODE_ACUTE);
	put(&glyphs[3], CS_ENDCHAR);
	putIndex(&charStrings, glyphs, 4);
	putDictInt(&priv, 500);
	put(&priv, OP_DEFAULT_WIDTH);
	putDictInt(&priv, 0);
	put(&priv, OP_NOMINAL_WIDTH);

	/* header, Name INDEX, then a Top DICT whose offsets are known once its size is */
	put(&font, 1);
	put(&font, 0);
	put(&font, 4);
	put(&font, 1);
	putIndex(&font, &name, 1);
	topAt = font.size;
	/* a Top DICT INDEX of one item of 3 x 6 + 5 bytes: 2 + 1 + 2 bytes before it */
	charsetAt = topAt + 5 + 23 + 2 + 2;	/* then the empty String and Global Subr INDEXes */
	charStringsAt = charsetAt + 1 + 2 * 3;
	privateAt = charStringsAt + charStrings.size;
	putDictInt(&top, (long)charsetAt);
	put(&top, OP_CHARSET);
	putDictInt(&top, (long)charStringsAt);
	put(&top, OP_CHARSTRINGS);
	putDictInt(&top, (long)priv.size);
	putDictInt(&top, (long)privateAt);
	put(&top, OP_PRIVATE);
	putIndex(&font, &top, 1);
	putIndex(&font, NULL, 0);
	putIndex(&font, NULL, 0);
	/* charset format 0: the string id of each glyph after .notdef */
	put(&font, 0);
	for (int i = 0; i < 3; i++) {
		put(&font, stringId(names[i]) >> 8);
		put(&font, stringId(names[i]) & 0xff);
	}
	putBytes(&font, &charStrings);
	putBytes(&font, &priv);
	memcpy(out, font.data, font.size);
	return font.size;
}

#endif
