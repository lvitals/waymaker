/*
 * test_docfont.c -- fonts as documents embed them (otfont.c, docfont.c)
 *
 * A bare CFF font is built here byte by byte, small enough to check by
 * hand: a .notdef, an "A" square with its own width, an "acute" with the
 * default width, and an "Aacute" made by seac from the two. A Type 1
 * font is built the same way and encrypted, with a flex, a hint
 * replacement and a seac, and read as PFA (binary and hexadecimal) and
 * PFB. An installed
 * TrueType font, when the machine has it, is read from memory and must
 * match the same file opened from disk.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "documentP.h"
#include "rasterdeviceP.h"
#include "fontdata.h"
#include "testfont.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRUETYPE_FONT "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"

static void testBareCFF(void)
{
	unsigned char data[512];
	size_t size = buildFont(data);
	W_FontFile *file = W_OpenFontData(data, size, 0);
	unsigned encoding[W_ENCODING_CODES];
	char name[32];

	CHECK(file != NULL);
	if (file == NULL)
		return;
	CHECK_INT(W_FontFileUnitsPerEm(file), 1000);
	CHECK_INT((int)W_FontFileGlyphCount(file), 4);
	CHECK_INT((int)W_FontFileGlyphByName(file, "A"), 1);
	CHECK_INT((int)W_FontFileGlyphByName(file, "Aacute"), 3);
	CHECK_INT((int)W_FontFileGlyphByName(file, "B"), 0);
	CHECK(W_FontFileGlyphName(file, 2, name, sizeof(name)) && strcmp(name, "acute") == 0);
	/* no encoding of its own: StandardEncoding */
	CHECK(W_FontFileBuiltinEncoding(file, encoding));
	CHECK_INT((int)encoding[CODE_A], 1);
	CHECK_INT((int)encoding[CODE_ACUTE], 2);
	CHECK_INT((int)encoding['B'], 0);
	W_CloseFontFile(file);
	/* not a font */
	CHECK(W_OpenFontData((const unsigned char *)"not a font at all", 17, 0) == NULL);
}

/* whether every point of the path, control points too, lies in [minX, maxX] x [minY, maxY] and the corners are reached */
static int boundedBy(const SX_Path *path, double minX, double minY, double maxX, double maxY)
{
	double lo[2] = { 1e300, 1e300 }, hi[2] = { -1e300, -1e300 };

	for (int i = 0; i < path->coordinateCount; i++) {
		double v = path->coordinates[i];

		lo[i % 2] = v < lo[i % 2] ? v : lo[i % 2];
		hi[i % 2] = v > hi[i % 2] ? v : hi[i % 2];
	}
	return path->coordinateCount > 0 && lo[0] == minX && lo[1] == minY && hi[0] == maxX && hi[1] == maxY;
}

static void testOutlines(void)
{
	unsigned char data[512];
	size_t size = buildFont(data);
	W_DocFont *font = W_DocOpenFont(data, size, 0);
	const SX_Path *path;
	double advance;

	CHECK(font != NULL);
	if (font == NULL)
		return;
	path = W_DocFontGlyph(font, 1, &advance);
	CHECK(path != NULL);
	CHECK(advance == 0.6);
	if (path) {
		CHECK(boundedBy(path, 0, 0, 0.5, 0.7));
		CHECK_INT(path->verbCount, 5);	/* move, three lines, close */
	}
	path = W_DocFontGlyph(font, 2, &advance);
	CHECK(advance == 0.5);	/* defaultWidthX */
	/* seac: A's square and the accent's, moved by (0.2, 0.8) */
	path = W_DocFontGlyph(font, 3, &advance);
	CHECK(advance == 0.6);
	if (path) {
		CHECK_INT(path->verbCount, 10);
		CHECK(boundedBy(path, 0, 0, 0.5, 0.9));
	}
	/* kept: the same outline the second time */
	CHECK(W_DocFontGlyph(font, 3, &advance) == path);
	CHECK(W_DocFontGlyph(font, 99, &advance) == NULL);
	W_DocCloseFont(font);
}

/* Type 1 (Adobe Type 1 Font Format) */
#define T1_HSTEM 1
#define T1_RLINETO 5
#define T1_CLOSEPATH 9
#define T1_CALLSUBR 10
#define T1_RETURN 11
#define T1_ESCAPE 12
#define T1_HSBW 13
#define T1_ENDCHAR 14
#define T1_RMOVETO 21
#define T1_SEAC 6
#define T1_CALLOTHERSUBR 16
#define T1_POP 17
#define T1_SETCURRENTPOINT 33
#define EEXEC_KEY 55665
#define CHARSTRING_KEY 4330
#define LEN_IV 4

static void encrypt(unsigned char *p, size_t n, unsigned short r)
{
	for (size_t i = 0; i < n; i++) {
		p[i] ^= (unsigned char)(r >> 8);
		r = (unsigned short)((p[i] + r) * 52845u + 22719u);
	}
}

static void putEscape(Bytes *b, int op)
{
	put(b, T1_ESCAPE);
	put(b, op);
}

/* numbers then an operator */
static void putOp(Bytes *b, int op, int count, const int *numbers)
{
	for (int i = 0; i < count; i++)
		putNumber(b, numbers[i]);
	put(b, op);
}

/* a charstring entry: name (or "dup n" for a Subr), its length, RD, the encrypted bytes, then end */
static void putCharString(Bytes *out, const char *head, const Bytes *cs, const char *end)
{
	Bytes encrypted = { { 0 }, 0 };
	char text[64];

	for (int i = 0; i < LEN_IV; i++)
		put(&encrypted, 0);
	putBytes(&encrypted, cs);
	encrypt(encrypted.data, encrypted.size, CHARSTRING_KEY);
	snprintf(text, sizeof(text), "%s %zu RD ", head, encrypted.size);
	putText(out, text);
	putBytes(out, &encrypted);
	putText(out, end);
}

/*
 * The Type 1 test font: an A with a flex on its top and a hint
 * replacement, an acute, an Aacute by seac. hexadecimal: the private
 * part as hex digits; pfb: in PFB segments.
 */
static size_t buildType1(unsigned char *out, int hexadecimal, int pfb)
{
	static Bytes clear, priv, font, cs;
	/* the flex: the reference point, then the six points of its two curves, as moves */
	static const int flex[7][2] = { { -250, 20 }, { 150, -20 }, { -50, 20 }, { -100, 0 },
					{ -100, 0 }, { -50, -20 }, { -100, 0 } };

	memset(&clear, 0, sizeof(clear));
	memset(&priv, 0, sizeof(priv));
	memset(&font, 0, sizeof(font));
	putText(&clear, "%!PS-AdobeFont-1.0: Test 001.000\n/FontMatrix [0.001 0 0 0.001 0 0] readonly def\n"
		"/FontBBox {0 0 1000 1000} readonly def\n/Encoding 256 array\n"
		"0 1 255 {1 index exch /.notdef put} for\ndup 65 /A put\ndup 194 /acute put\nreadonly def\n"
		"currentfile eexec\n");
	for (int i = 0; i < LEN_IV; i++)
		put(&priv, 0);
	putText(&priv, "dup /Private 8 dict dup begin\n/RD{string currentfile exch readstring pop}executeonly def\n"
		"/lenIV 4 def\n/Subrs 5 array\n");
	/* the standard Subrs 0 to 3 of flex and hint replacement, and 4: hints */
	memset(&cs, 0, sizeof(cs));
	putNumber(&cs, 3);	/* fd x y 0 callsubr: three arguments for OtherSubr 0 */
	putNumber(&cs, 0);
	putEscape(&cs, T1_CALLOTHERSUBR);
	putEscape(&cs, T1_POP);
	putEscape(&cs, T1_POP);
	putEscape(&cs, T1_SETCURRENTPOINT);
	put(&cs, T1_RETURN);
	putCharString(&priv, "dup 0", &cs, " NP\n");
	for (int subr = 1; subr <= 2; subr++) {
		memset(&cs, 0, sizeof(cs));
		putNumber(&cs, 0);
		putNumber(&cs, subr);
		putEscape(&cs, T1_CALLOTHERSUBR);
		put(&cs, T1_RETURN);
		putCharString(&priv, subr == 1 ? "dup 1" : "dup 2", &cs, " NP\n");
	}
	memset(&cs, 0, sizeof(cs));
	put(&cs, T1_RETURN);
	putCharString(&priv, "dup 3", &cs, " NP\n");
	memset(&cs, 0, sizeof(cs));
	putOp(&cs, T1_HSTEM, 2, (const int[]){ 0, 50 });
	put(&cs, T1_RETURN);
	putCharString(&priv, "dup 4", &cs, " NP\n");
	putText(&priv, "ND\n2 index /CharStrings 4 dict dup begin\n");

	memset(&cs, 0, sizeof(cs));
	putOp(&cs, T1_HSBW, 2, (const int[]){ 0, 500 });
	put(&cs, T1_ENDCHAR);
	putCharString(&priv, "/.notdef", &cs, " ND\n");
	/* A: from (50, 0), right, up, then a flex back left along the top to (50, 700) */
	memset(&cs, 0, sizeof(cs));
	putOp(&cs, T1_HSBW, 2, (const int[]){ 50, 600 });
	putNumber(&cs, 4);	/* hint replacement: Subr 4 */
	putNumber(&cs, 1);
	putNumber(&cs, 3);
	putEscape(&cs, T1_CALLOTHERSUBR);
	putEscape(&cs, T1_POP);
	put(&cs, T1_CALLSUBR);
	putOp(&cs, T1_RMOVETO, 2, (const int[]){ 0, 0 });
	putOp(&cs, T1_RLINETO, 2, (const int[]){ 500, 0 });
	putOp(&cs, T1_RLINETO, 2, (const int[]){ 0, 700 });
	putOp(&cs, T1_CALLSUBR, 1, (const int[]){ 1 });
	for (int i = 0; i < 7; i++) {
		putOp(&cs, T1_RMOVETO, 2, flex[i]);
		putOp(&cs, T1_CALLSUBR, 1, (const int[]){ 2 });
	}
	putOp(&cs, T1_CALLSUBR, 4, (const int[]){ 50, 50, 700, 0 });
	put(&cs, T1_CLOSEPATH);
	put(&cs, T1_ENDCHAR);
	putCharString(&priv, "/A", &cs, " ND\n");
	/* acute: no side bearing, a 100 square */
	memset(&cs, 0, sizeof(cs));
	putOp(&cs, T1_HSBW, 2, (const int[]){ 0, 200 });
	putOp(&cs, T1_RMOVETO, 2, (const int[]){ 0, 0 });
	putOp(&cs, T1_RLINETO, 2, (const int[]){ 100, 0 });
	putOp(&cs, T1_RLINETO, 2, (const int[]){ 0, 100 });
	putOp(&cs, T1_RLINETO, 2, (const int[]){ -100, 0 });
	put(&cs, T1_CLOSEPATH);
	put(&cs, T1_ENDCHAR);
	putCharString(&priv, "/acute", &cs, " ND\n");
	/* Aacute: seac, the accent's origin 250, 800 from the side bearing point */
	memset(&cs, 0, sizeof(cs));
	putOp(&cs, T1_HSBW, 2, (const int[]){ 50, 600 });
	putNumber(&cs, 0);
	putNumber(&cs, 250);
	putNumber(&cs, 800);
	putNumber(&cs, CODE_A);
	putNumber(&cs, CODE_ACUTE);
	putEscape(&cs, T1_SEAC);
	putCharString(&priv, "/Aacute", &cs, " ND\n");
	putText(&priv, "end\nend\nreadonly put\nmark currentfile closefile\n");
	encrypt(priv.data, priv.size, EEXEC_KEY);

	if (pfb) {
		/* an ASCII segment, a binary one, the end */
		put(&font, 0x80);
		put(&font, 1);
		for (int i = 0; i < 4; i++)
			put(&font, (int)(clear.size >> (8 * i) & 0xff));
		putBytes(&font, &clear);
		put(&font, 0x80);
		put(&font, 2);
		for (int i = 0; i < 4; i++)
			put(&font, (int)(priv.size >> (8 * i) & 0xff));
		putBytes(&font, &priv);
		put(&font, 0x80);
		put(&font, 3);
	} else {
		putBytes(&font, &clear);
		if (hexadecimal) {
			for (size_t i = 0; i < priv.size; i++) {
				char hex[3];

				snprintf(hex, sizeof(hex), "%02x", priv.data[i]);
				putText(&font, hex);
				if (i % 32 == 31)
					put(&font, '\n');
			}
		} else {
			putBytes(&font, &priv);
		}
		putText(&font, "\n0000000000000000000000000000000000000000000000000000000000000000\ncleartomark\n");
	}
	memcpy(out, font.data, font.size);
	return font.size;
}

/* the points of a glyph path (fontdata.h) as text: "M x,y L x,y C x,y x,y x,y ..." */
static void describe(const unsigned char *s, char *out, size_t size)
{
	long x = 0, y = 0;
	size_t n = 0;

	out[0] = 0;
	for (;;) {
		unsigned command = *s++;

		if (command == W_PATH_END)
			break;
		n += (size_t)snprintf(out + n, size - n, "%s%c", n ? " " : "",
				      command == W_PATH_MOVE ? 'M' : command == W_PATH_LINE ? 'L' : 'C');
		for (int i = 0; i < (command == W_PATH_CURVE ? 3 : 1); i++) {
			for (int k = 0; k < 2; k++) {
				unsigned long z = 0;
				int shift = 0;
				long v;

				for (;;) {
					unsigned b = *s++;

					z |= (unsigned long)(b & 0x7f) << shift;
					if (!(b & 0x80))
						break;
					shift += 7;
				}
				v = (z & 1) ? -(long)((z + 1) >> 1) : (long)(z >> 1);
				if (k == 0)
					x += v;
				else
					y += v;
			}
			n += (size_t)snprintf(out + n, size - n, " %ld,%ld", x, y);
		}
		if (n >= size)
			return;
	}
}

static void testType1(void)
{
	static unsigned char data[4096];
	static const char *const expectedA =
		"M 50,0 L 550,0 L 550,700 C 450,700 400,720 300,720 C 200,720 150,700 50,700";
	static const char *const expectedAacute =
		"M 50,0 L 550,0 L 550,700 C 450,700 400,720 300,720 C 200,720 150,700 50,700"
		" M 300,800 L 400,800 L 400,900 L 300,900";
	const char *forms[] = { "binary", "hexadecimal", "PFB" };

	for (int form = 0; form < 3; form++) {
		size_t size = buildType1(data, form == 1, form == 2);
		W_FontFile *file = W_OpenFontData(data, size, 0);
		unsigned encoding[W_ENCODING_CODES], advance;
		char text[512], name[32];

		CHECK(file != NULL);
		if (file == NULL) {
			printf("  the %s font did not open\n", forms[form]);
			continue;
		}
		CHECK_INT(W_FontFileUnitsPerEm(file), 1000);
		CHECK_INT((int)W_FontFileGlyphCount(file), 4);
		CHECK_INT((int)W_FontFileGlyphByName(file, "A"), 1);
		CHECK(W_FontFileGlyphName(file, 3, name, sizeof(name)) && strcmp(name, "Aacute") == 0);
		CHECK(W_FontFileBuiltinEncoding(file, encoding));
		CHECK_INT((int)encoding[CODE_A], 1);
		CHECK_INT((int)encoding[CODE_ACUTE], 2);
		CHECK_INT((int)encoding['B'], 0);
		describe(W_FontFileGlyphPath(file, 1, &advance), text, sizeof(text));
		CHECK_STR(text, expectedA);
		CHECK_INT((int)advance, 600);
		describe(W_FontFileGlyphPath(file, 3, &advance), text, sizeof(text));
		CHECK_STR(text, expectedAacute);
		CHECK_INT((int)advance, 600);
		W_CloseFontFile(file);
	}
	/* a delimiter out of place in the clear text is read past, not looped on */
	{
		static const char stray[] = "%!PS-AdobeFont-1.0: Stray\n) > ] } /Encoding ) def\ncurrentfile eexec\n0000";

		CHECK(W_OpenFontData((const unsigned char *)stray, sizeof(stray) - 1, 0) == NULL);
	}
	/* broken: the private part cut short */
	{
		size_t size = buildType1(data, 0, 0);

		for (size_t cut = 0; cut < size; cut += 7) {
			W_FontFile *file = W_OpenFontData(data, cut, 0);

			if (file) {
				unsigned advance;

				for (unsigned g = 0; g < W_FontFileGlyphCount(file); g++)
					W_FontFileGlyphPath(file, g, &advance);
				W_CloseFontFile(file);
			}
		}
	}
}

static void testTrueTypeFromMemory(void)
{
	FILE *fp = fopen(TRUETYPE_FONT, "rb");
	unsigned char *data;
	long size;
	W_FontFile *memory, *disk;
	unsigned glyph, a1, a2;
	size_t length = 0;
	char name[32];

	if (fp == NULL) {
		printf("  (%s missing: TrueType checks skipped)\n", TRUETYPE_FONT);
		return;
	}
	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	rewind(fp);
	data = malloc((size_t)size);
	CHECK(fread(data, 1, (size_t)size, fp) == (size_t)size);
	fclose(fp);
	memory = W_OpenFontData(data, (size_t)size, 0);
	free(data);		/* the font keeps its own copy */
	disk = W_OpenFontFile(TRUETYPE_FONT, 0);
	CHECK(memory != NULL && disk != NULL);
	if (memory && disk) {
		CHECK(W_FontFileCmapGlyph(memory, 3, 1, 'A', &glyph));
		CHECK(glyph != 0 && glyph == W_FontFileGlyphIndex(disk, 'A'));
		CHECK(W_FontFileGlyphByName(memory, "A") == glyph);
		CHECK(W_FontFileGlyphName(memory, glyph, name, sizeof(name)) && strcmp(name, "A") == 0);
		CHECK(!W_FontFileCmapGlyph(memory, 7, 7, 'A', &glyph));	/* no such subtable */
		CHECK(!W_FontFileBuiltinEncoding(memory, (unsigned[W_ENCODING_CODES]){ 0 }));
		glyph = W_FontFileGlyphIndex(disk, 0xE9);
		{
			const unsigned char *p = W_FontFileGlyphPath(memory, glyph, &a1);
			unsigned char copy[4096];

			while (p[length] != W_PATH_END && length < sizeof(copy))
				length++;
			memcpy(copy, p, length);
			CHECK(memcmp(copy, W_FontFileGlyphPath(disk, glyph, &a2), length) == 0);
			CHECK(a1 == a2);
		}
	}
	W_CloseFontFile(memory);
	W_CloseFontFile(disk);
}

static void testDrawnGlyph(void)
{
	unsigned char data[512];
	size_t size = buildFont(data);
	W_DocFont *font = W_DocOpenFont(data, size, 0);
	RImage *image = RCreateImage(20, 20, 0);
	W_RasterDevice raster;
	W_DocPaint black = W_DocSolidPaint(0, 0, 0);
	/* 10 points a size, the baseline at y 15, y down */
	SX_Matrix glyphToPage = { 10, 0, 0, -10, 2, 15 };
	const unsigned char *p;

	if (font == NULL || image == NULL) {
		CHECK(0);
		return;
	}
	W_InitRasterDevice(&raster, image, 1);
	raster.device.ops->fillGlyph(&raster.device, W_DocFontHandle(font), 1, glyphToPage, &black, "A");
	CHECK(W_FinishRasterDevice(&raster));
	/* A is 5 x 7 points: x 2 to 7, y 8 to 15 */
	p = image->data + (10 * 20 + 4) * 3;
	CHECK(p[0] == 0);
	p = image->data + (10 * 20 + 8) * 3;
	CHECK(p[0] == 255);
	p = image->data + (7 * 20 + 4) * 3;
	CHECK(p[0] == 255);
	RReleaseImage(image);
	W_DocCloseFont(font);
}

int main(void)
{
	RUN(testBareCFF);
	RUN(testOutlines);
	RUN(testType1);
	RUN(testTrueTypeFromMemory);
	RUN(testDrawnGlyph);
	return testsDone();
}
