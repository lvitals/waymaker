/*
 * woff2.c -- WOFF 2.0 unpacked to the sfnt it wraps (woffP.h)
 *
 * WOFF File Format 2.0 (W3C Recommendation, 2024): a 48 byte header, a
 * directory of a variable size an entry (a flags byte naming a known tag
 * and a transform, the tag itself when not known, the lengths as
 * UIntBase128), then every table in one Brotli stream, in the
 * directory's order. Three tables may come transformed (5): glyf split
 * in streams (the number of contours, of points, the points' flags and
 * coordinates as triplets, the composites, the bounding boxes, the
 * instructions), its loca left out and rebuilt from it, and hmtx without
 * the left side bearings equal to the glyphs' xMin. The sfnt made of it:
 * the offset table of OpenType, its records sorted by tag, each table on
 * a four byte boundary with its checksum, and head's checkSumAdjustment
 * and indexToLocFormat set for what was rebuilt.
 *
 * The glyphs are written back plainly (OpenType 5.3.3, without the
 * repeat flag): each coordinate as a byte when it fits, two otherwise.
 * Collections ("ttcf") are not read: a web font is one font.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "woffP.h"

#include "webbaseP.h"

#include <stdint.h>
#include <string.h>

#define WOFF2_HEADER 48
#define SFNT_HEADER 12
#define SFNT_RECORD 16
#define ALIGNMENT 4
#define TAG_FOLLOWS 63		/* the low six bits of a directory entry's flags: an arbitrary tag follows (4.1) */
#define TRANSFORM_SHIFT 6	/* the transform version: the flags' two high bits */
#define GLYF_NULL_TRANSFORM 3	/* glyf and loca as they are (4.1) */
#define HMTX_TRANSFORM 1	/* hmtx without its side bearings (5.4) */
#define BASE128_BYTES_MAX 5
#define WORD_CODE 253		/* 255UInt16 (3.1): two bytes follow */
#define ONE_MORE_BYTE_CODE2 254	/* one byte follows, plus 2 * 253 */
#define ONE_MORE_BYTE_CODE1 255	/* one byte follows, plus 253 */
#define LOWEST_U_CODE 253
#define GLYF_STREAMS 7		/* nContour, nPoints, flag, glyph, composite, bbox, instruction (5.1) */
#define GLYF_HEADER (8 + 4 * GLYF_STREAMS)
#define OVERLAP_BITMAP 1	/* optionFlags bit 0: the overlapSimpleBitmap follows the streams */
#define BBOX_BITMAP_WORD 32	/* the bboxBitmap is 4 * floor((numGlyphs + 31) / 32) bytes */
#define OFF_CURVE 0x80		/* a triplet flag's high bit (5.2) */
#define COMPOSITE (-1)		/* numberOfContours of a composite glyph */
#define POINTS_MAX 65536	/* endPtsOfContours are UInt16 */
/* the glyph flags of OpenType's glyf (5.3.3) */
#define ON_CURVE_POINT 0x01
#define X_SHORT_VECTOR 0x02
#define Y_SHORT_VECTOR 0x04
#define X_IS_SAME_OR_POSITIVE 0x10
#define Y_IS_SAME_OR_POSITIVE 0x20
#define OVERLAP_SIMPLE 0x40
#define SHORT_MAX 255
/* the component flags of a composite glyph */
#define ARG_1_AND_2_ARE_WORDS 0x0001
#define WE_HAVE_A_SCALE 0x0008
#define MORE_COMPONENTS 0x0020
#define WE_HAVE_AN_X_AND_Y_SCALE 0x0040
#define WE_HAVE_A_TWO_BY_TWO 0x0080
#define WE_HAVE_INSTRUCTIONS 0x0100
/* where head and hhea hold what is rebuilt (OpenType 5.2) */
#define HEAD_CHECKSUM_ADJUSTMENT 8
#define HEAD_INDEX_TO_LOC_FORMAT 50
#define HEAD_LENGTH 54
#define HHEA_NUMBER_OF_HMETRICS 34
#define HHEA_LENGTH 36
#define CHECKSUM_MAGIC 0xB1B0AFBAu
#define SHORT_LOCA_MAX 0x20000u	/* the short loca holds offsets / 2 in UInt16 */

#define TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
#define TAG_GLYF TAG('g', 'l', 'y', 'f')
#define TAG_LOCA TAG('l', 'o', 'c', 'a')
#define TAG_HMTX TAG('h', 'm', 't', 'x')
#define TAG_HHEA TAG('h', 'h', 'e', 'a')
#define TAG_HEAD TAG('h', 'e', 'a', 'd')
#define FLAVOR_COLLECTION TAG('t', 't', 'c', 'f')

/* bytes read in order; failed once read past their end */
typedef struct {
	const unsigned char *p;
	size_t size, at;
	int failed;
} Stream;

/* a buffer that grows */
typedef struct {
	unsigned char *p;
	size_t size, capacity;
} Out;

typedef struct {
	uint32_t tag;
	unsigned transform;
	uint32_t origLength;
	size_t at, length;	/* in the decoded stream */
	int transformed;
	const unsigned char *data;	/* the sfnt table */
	size_t dataLength;
} Table;

static const unsigned char *take(Stream *s, size_t n)
{
	const unsigned char *p;

	if (s->failed || n > s->size - s->at) {
		s->failed = 1;
		return NULL;
	}
	p = s->p + s->at;
	s->at += n;
	return p;
}

static unsigned u8(Stream *s)
{
	const unsigned char *p = take(s, 1);

	return p ? p[0] : 0;
}

static unsigned u16(Stream *s)
{
	const unsigned char *p = take(s, 2);

	return p ? (unsigned)p[0] << 8 | p[1] : 0;
}

static int s16(Stream *s)
{
	return (int16_t)u16(s);
}

static uint32_t u32(Stream *s)
{
	const unsigned char *p = take(s, 4);

	return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
}

/* 255UInt16 (3.1) */
static unsigned read255(Stream *s)
{
	unsigned code = u8(s);

	if (code == WORD_CODE)
		return u16(s);
	if (code == ONE_MORE_BYTE_CODE1)
		return u8(s) + LOWEST_U_CODE;
	if (code == ONE_MORE_BYTE_CODE2)
		return u8(s) + LOWEST_U_CODE * 2;
	return code;
}

/* UIntBase128 (3.1): no leading zeros, at most five bytes, within 32 bits */
static uint32_t base128(Stream *s)
{
	uint32_t value = 0;

	for (int i = 0; i < BASE128_BYTES_MAX; i++) {
		unsigned byte = u8(s);

		if ((i == 0 && byte == 0x80) || (value & 0xFE000000u)) {
			s->failed = 1;
			return 0;
		}
		value = value << 7 | (byte & 0x7F);
		if ((byte & 0x80) == 0)
			return value;
	}
	s->failed = 1;
	return 0;
}

static uint32_t get32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static size_t padded(size_t n)
{
	return (n + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

/* room for n more bytes; 0 past the largest font */
static int reserve(Out *o, size_t n)
{
	if (n > W_FONT_MAX_BYTES - o->size)
		return 0;
	if (o->size + n > o->capacity) {
		size_t capacity = o->capacity ? o->capacity : 4096;

		while (capacity < o->size + n)
			capacity *= 2;
		o->p = SX_Realloc(o->p, capacity);
		o->capacity = capacity;
	}
	return 1;
}

static void add16(Out *o, unsigned v)
{
	put16(o->p + o->size, v);
	o->size += 2;
}

/* the bit of glyph i in a bitmap, glyph 0 the first byte's highest bit */
static int bit(const unsigned char *bitmap, unsigned i)
{
	return bitmap[i >> 3] & (0x80 >> (i & 7));
}

/* a simple glyph of contours (5.1): its points from the streams, written as OpenType's glyf; 0 when broken */
static int simpleGlyph(Stream *st, int contours, const int *bbox, int overlap, Out *glyf, int *xMin)
{
	Stream *points = &st[1], *flags = &st[2], *glyph = &st[3], *instructions = &st[6];
	size_t total = 0, instructionLength, worst;
	const unsigned char *flagBytes, *code;
	int *xs, *ys, x = 0, y = 0, box[4];
	size_t startEnds;
	unsigned char *f;

	if (!reserve(glyf, 10 + (size_t)contours * 2))
		return 0;
	add16(glyf, (unsigned)contours);
	glyf->size += 8;	/* the bounding box, once known */
	startEnds = glyf->size;
	for (int c = 0; c < contours; c++) {
		total += read255(points);
		if (points->failed || total == 0 || total > POINTS_MAX)
			return 0;
		add16(glyf, (unsigned)(total - 1));
	}
	flagBytes = take(flags, total);
	if (flagBytes == NULL)
		return 0;
	xs = SX_Alloc(sizeof(int) * total * 2);
	ys = xs + total;
	for (size_t i = 0; i < total; i++) {
		const W_WOFF2Triplet *t = &W_WOFF2Triplets[flagBytes[i] & ~OFF_CURVE];
		uint32_t bits = 0;
		int dx, dy, used = t->bytes - 1;

		code = take(glyph, (size_t)used);
		if (code == NULL) {
			SX_Free(xs);
			return 0;
		}
		for (int k = 0; k < used; k++)
			bits = bits << 8 | code[k];
		dx = t->xSign * (int)((bits >> t->yBits & ((1u << t->xBits) - 1)) + t->deltaX);
		dy = t->ySign * (int)((bits & ((1u << t->yBits) - 1)) + t->deltaY);
		x += dx;
		y += dy;
		xs[i] = dx;
		ys[i] = dy;
		if (i == 0) {
			box[0] = box[2] = x;
			box[1] = box[3] = y;
		} else {
			box[0] = x < box[0] ? x : box[0];
			box[1] = y < box[1] ? y : box[1];
			box[2] = x > box[2] ? x : box[2];
			box[3] = y > box[3] ? y : box[3];
		}
	}
	if (bbox)
		memcpy(box, bbox, sizeof(box));
	for (int k = 0; k < 4; k++)
		put16(glyf->p + startEnds - 8 + 2 * (size_t)k, (unsigned)(box[k] & 0xFFFF));
	*xMin = box[0];
	instructionLength = read255(glyph);
	code = take(instructions, instructionLength);
	/* the instructions, then for each point a flag and up to two bytes of x and of y */
	worst = 2 + instructionLength + total * 5;
	if (glyph->failed || code == NULL || !reserve(glyf, worst)) {
		SX_Free(xs);
		return 0;
	}
	add16(glyf, (unsigned)instructionLength);
	memcpy(glyf->p + glyf->size, code, instructionLength);
	glyf->size += instructionLength;
	f = glyf->p + glyf->size;
	for (size_t i = 0; i < total; i++) {
		unsigned char flag = (flagBytes[i] & OFF_CURVE) ? 0 : ON_CURVE_POINT;

		if (xs[i] == 0)
			flag |= X_IS_SAME_OR_POSITIVE;
		else if (xs[i] >= -SHORT_MAX && xs[i] <= SHORT_MAX)
			flag |= X_SHORT_VECTOR | (xs[i] > 0 ? X_IS_SAME_OR_POSITIVE : 0);
		if (ys[i] == 0)
			flag |= Y_IS_SAME_OR_POSITIVE;
		else if (ys[i] >= -SHORT_MAX && ys[i] <= SHORT_MAX)
			flag |= Y_SHORT_VECTOR | (ys[i] > 0 ? Y_IS_SAME_OR_POSITIVE : 0);
		if (i == 0 && overlap)
			flag |= OVERLAP_SIMPLE;
		f[i] = flag;
	}
	glyf->size += total;
	for (int axis = 0; axis < 2; axis++) {
		const int *d = axis ? ys : xs;
		unsigned shortBit = axis ? Y_SHORT_VECTOR : X_SHORT_VECTOR;
		unsigned sameBit = axis ? Y_IS_SAME_OR_POSITIVE : X_IS_SAME_OR_POSITIVE;

		for (size_t i = 0; i < total; i++) {
			if (f[i] & shortBit)
				glyf->p[glyf->size++] = (unsigned char)(d[i] < 0 ? -d[i] : d[i]);
			else if (!(f[i] & sameBit))
				add16(glyf, (unsigned)(d[i] & 0xFFFF));
		}
	}
	SX_Free(xs);
	return 1;
}

/* a composite glyph (5.1): its components and instructions copied, its bounding box given; 0 when broken */
static int compositeGlyph(Stream *st, const int *bbox, Out *glyf)
{
	Stream *composite = &st[4], *glyph = &st[3], *instructions = &st[6];
	unsigned flags;
	int haveInstructions = 0;

	if (!reserve(glyf, 10))
		return 0;
	add16(glyf, (unsigned)(COMPOSITE & 0xFFFF));
	for (int k = 0; k < 4; k++)
		add16(glyf, (unsigned)(bbox[k] & 0xFFFF));
	do {
		size_t arguments;
		const unsigned char *p;

		flags = u16(composite);
		/* the glyph index, the two arguments, a scale, two or a matrix */
		arguments = 2 + ((flags & ARG_1_AND_2_ARE_WORDS) ? 4 : 2)
			    + ((flags & WE_HAVE_A_SCALE)	   ? 2
			       : (flags & WE_HAVE_AN_X_AND_Y_SCALE) ? 4
			       : (flags & WE_HAVE_A_TWO_BY_TWO)	   ? 8
								   : 0);
		p = take(composite, arguments);
		if (p == NULL || !reserve(glyf, 2 + arguments))
			return 0;
		add16(glyf, flags);
		memcpy(glyf->p + glyf->size, p, arguments);
		glyf->size += arguments;
		haveInstructions |= (flags & WE_HAVE_INSTRUCTIONS) != 0;
	} while (flags & MORE_COMPONENTS);
	if (haveInstructions) {
		size_t length = read255(glyph);
		const unsigned char *code = take(instructions, length);

		if (glyph->failed || code == NULL || !reserve(glyf, 2 + length))
			return 0;
		add16(glyf, (unsigned)length);
		memcpy(glyf->p + glyf->size, code, length);
		glyf->size += length;
	}
	return 1;
}

/* the transformed glyf (5.1) rebuilt, and its loca (5.3); each glyph's xMin kept for hmtx. 0 when broken */
static int rebuildGlyf(const unsigned char *data, size_t length, Out *glyf, Out *loca, int **xMins,
		       unsigned *glyphs, unsigned *indexFormat)
{
	Stream head = { data, length, 0, 0 }, st[GLYF_STREAMS];
	unsigned optionFlags, numGlyphs;
	const unsigned char *bboxBitmap, *overlapBitmap = NULL;
	size_t at = GLYF_HEADER, bitmapLength;
	int ok = 0;

	u16(&head);	/* reserved */
	optionFlags = u16(&head);
	numGlyphs = u16(&head);
	*indexFormat = u16(&head);
	for (int k = 0; k < GLYF_STREAMS; k++) {
		uint32_t n = u32(&head);

		if (head.failed || n > length - at)
			return 0;
		st[k] = (Stream){ data + at, n, 0, 0 };
		at += n;
	}
	if (optionFlags & OVERLAP_BITMAP) {
		size_t n = ((size_t)numGlyphs + 7) / 8;

		if (n > length - at)
			return 0;
		overlapBitmap = data + at;
	}
	bitmapLength = ((size_t)numGlyphs + BBOX_BITMAP_WORD - 1) / BBOX_BITMAP_WORD * 4;
	bboxBitmap = take(&st[5], bitmapLength);
	if (bboxBitmap == NULL)
		return 0;
	*glyphs = numGlyphs;
	*xMins = SX_Alloc(sizeof(int) * (numGlyphs + 1u));
	if (!reserve(loca, ((size_t)numGlyphs + 1) * 4))
		goto done;
	for (unsigned i = 0; i < numGlyphs; i++) {
		int contours = s16(&st[0]), box[4], hasBox = bit(bboxBitmap, i);

		put32(loca->p + (size_t)i * 4, (uint32_t)glyf->size);
		(*xMins)[i] = 0;
		if (hasBox)
			for (int k = 0; k < 4; k++)
				box[k] = s16(&st[5]);
		if (st[0].failed || st[5].failed)
			goto done;
		if (contours == 0) {
			if (hasBox)
				goto done;	/* an empty glyph has no box */
		} else if (contours == COMPOSITE) {
			if (!hasBox || !compositeGlyph(st, box, glyf))
				goto done;	/* a composite has its box given */
			(*xMins)[i] = box[0];
		} else if (contours > 0) {
			if (!simpleGlyph(st, contours, hasBox ? box : NULL, overlapBitmap && bit(overlapBitmap, i), glyf,
					 &(*xMins)[i]))
				goto done;
		} else {
			goto done;
		}
		/* each glyph on a four byte boundary: the long loca's and the short one's */
		if (!reserve(glyf, ALIGNMENT))
			goto done;
		while (glyf->size % ALIGNMENT)
			glyf->p[glyf->size++] = 0;
	}
	put32(loca->p + (size_t)numGlyphs * 4, (uint32_t)glyf->size);
	loca->size = ((size_t)numGlyphs + 1) * 4;
	if (*indexFormat == 0) {
		/* the short loca: offsets / 2 */
		if (glyf->size >= SHORT_LOCA_MAX)
			goto done;
		for (size_t i = 0; i <= numGlyphs; i++)
			put16(loca->p + i * 2, get32(loca->p + i * 4) / 2);
		loca->size = ((size_t)numGlyphs + 1) * 2;
	}
	ok = 1;
done:
	return ok;
}

/* the transformed hmtx (5.4) rebuilt with the glyphs' xMin; 0 when broken */
static int rebuildHmtx(const unsigned char *data, size_t length, const unsigned char *hhea, size_t hheaLength,
		       const int *xMins, unsigned glyphs, Out *hmtx)
{
	Stream s = { data, length, 0, 0 };
	unsigned flags = u8(&s), metrics;
	unsigned char *advances;

	if (hhea == NULL || hheaLength < HHEA_LENGTH || (flags & 3) == 0 || (flags & ~3u))
		return 0;
	metrics = (unsigned)hhea[HHEA_NUMBER_OF_HMETRICS] << 8 | hhea[HHEA_NUMBER_OF_HMETRICS + 1];
	if (metrics == 0 || metrics > glyphs || !reserve(hmtx, (size_t)metrics * 4 + (size_t)(glyphs - metrics) * 2))
		return 0;
	advances = hmtx->p;
	for (unsigned i = 0; i < metrics; i++)
		put16(advances + (size_t)i * 4, u16(&s));
	for (unsigned i = 0; i < metrics; i++)
		put16(advances + (size_t)i * 4 + 2, (unsigned)(((flags & 1) ? xMins[i] : s16(&s)) & 0xFFFF));
	for (unsigned i = metrics; i < glyphs; i++)
		put16(advances + (size_t)metrics * 4 + (size_t)(i - metrics) * 2,
		      (unsigned)(((flags & 2) ? xMins[i] : s16(&s)) & 0xFFFF));
	hmtx->size = (size_t)metrics * 4 + (size_t)(glyphs - metrics) * 2;
	return !s.failed;
}

static uint32_t checksum(const unsigned char *p, size_t length)
{
	uint32_t sum = 0;

	for (size_t i = 0; i < length; i += 4) {
		unsigned char word[4] = { 0 };

		memcpy(word, p + i, length - i < 4 ? length - i : 4);
		sum += get32(word);
	}
	return sum;
}

unsigned char *W_UnpackWOFF2(const SXPlatform *platform, const unsigned char *bytes, size_t size, size_t *outSize)
{
	Stream file = { bytes, size, 0, 0 };
	Table *tables = NULL;
	Out glyf = { 0 }, loca = { 0 }, hmtx = { 0 };
	unsigned char *stream = NULL, *out = NULL;
	int *xMins = NULL;
	unsigned count, glyphs = 0, indexFormat = 0, searchRange = 1, entrySelector = 0;
	uint32_t flavor, compressed;
	size_t total = 0, got = 0, sfnt;
	Table *glyfTable = NULL, *locaTable = NULL, *hmtxTable = NULL, *hheaTable = NULL, *headTable = NULL;

	if (platform == NULL || platform->brotliDecode == NULL || W_FontKindOf(bytes, size) != W_FontWOFF2
	    || size < WOFF2_HEADER)
		return NULL;
	u32(&file);	/* signature */
	flavor = u32(&file);
	if (flavor == FLAVOR_COLLECTION || u32(&file) > size)
		return NULL;
	count = u16(&file);
	u16(&file);	/* reserved */
	u32(&file);	/* totalSfntSize: a hint only */
	compressed = u32(&file);
	file.at = WOFF2_HEADER;
	if (count == 0)
		return NULL;
	tables = SX_Alloc(sizeof(Table) * count);
	memset(tables, 0, sizeof(Table) * count);
	for (unsigned i = 0; i < count; i++) {
		Table *t = &tables[i];
		unsigned flags = u8(&file);
		int glyfOrLoca;

		if ((flags & TAG_FOLLOWS) == TAG_FOLLOWS) {
			t->tag = u32(&file);
		} else {
			const char *k = W_WOFF2KnownTags[flags & TAG_FOLLOWS];

			t->tag = TAG(k[0], k[1], k[2], k[3]);
		}
		t->transform = flags >> TRANSFORM_SHIFT;
		t->origLength = base128(&file);
		glyfOrLoca = t->tag == TAG_GLYF || t->tag == TAG_LOCA;
		t->transformed = glyfOrLoca ? t->transform != GLYF_NULL_TRANSFORM : t->transform != 0;
		/* the transforms defined: glyf and loca 0 (3 none), hmtx 1 (0 none); any other refuses the font */
		if (t->transformed && !(glyfOrLoca && t->transform == 0) && !(t->tag == TAG_HMTX && t->transform == HMTX_TRANSFORM))
			goto fail;
		t->length = t->transformed ? base128(&file) : t->origLength;
		if (file.failed || t->length > W_FONT_MAX_BYTES - total)
			goto fail;
		t->at = total;
		total += t->length;
		for (unsigned k = 0; k < i; k++)
			if (tables[k].tag == t->tag)
				goto fail;
		if (t->tag == TAG_GLYF)
			glyfTable = t;
		else if (t->tag == TAG_LOCA)
			locaTable = t;
		else if (t->tag == TAG_HMTX)
			hmtxTable = t;
		else if (t->tag == TAG_HHEA)
			hheaTable = t;
		else if (t->tag == TAG_HEAD)
			headTable = t;
	}
	if (compressed > size - file.at)
		goto fail;
	stream = platform->brotliDecode(platform->data, bytes + file.at, compressed, total, &got);
	if (stream == NULL || got != total)
		goto fail;
	for (unsigned i = 0; i < count; i++) {
		tables[i].data = stream + tables[i].at;
		tables[i].dataLength = tables[i].length;
	}
	/* glyf and loca transformed together, loca holding nothing of its own (5.3) */
	if ((glyfTable && glyfTable->transformed) != (locaTable && locaTable->transformed))
		goto fail;
	if (glyfTable && glyfTable->transformed) {
		if (locaTable->length != 0
		    || !rebuildGlyf(glyfTable->data, glyfTable->length, &glyf, &loca, &xMins, &glyphs, &indexFormat)
		    || indexFormat > 1 || locaTable->origLength != ((size_t)glyphs + 1) * (indexFormat ? 4 : 2))
			goto fail;
		glyfTable->data = glyf.p;
		glyfTable->dataLength = glyf.size;
		locaTable->data = loca.p;
		locaTable->dataLength = loca.size;
	}
	if (hmtxTable && hmtxTable->transformed) {
		if (xMins == NULL
		    || !rebuildHmtx(hmtxTable->data, hmtxTable->length, hheaTable ? hheaTable->data : NULL,
				    hheaTable ? hheaTable->dataLength : 0, xMins, glyphs, &hmtx))
			goto fail;
		hmtxTable->data = hmtx.p;
		hmtxTable->dataLength = hmtx.size;
	}
	if (headTable == NULL || headTable->dataLength < HEAD_LENGTH)
		goto fail;

	/* the sfnt: the offset table, the records sorted by tag, the tables */
	sfnt = SFNT_HEADER + (size_t)count * SFNT_RECORD;
	for (unsigned i = 0; i < count; i++) {
		if (padded(tables[i].dataLength) > W_FONT_MAX_BYTES - sfnt)
			goto fail;
		sfnt += padded(tables[i].dataLength);
	}
	for (unsigned i = 1; i < count; i++)
		for (unsigned k = i; k > 0 && tables[k - 1].tag > tables[k].tag; k--) {
			Table swap = tables[k];

			tables[k] = tables[k - 1];
			tables[k - 1] = swap;
		}
	out = SX_Alloc(sfnt);
	memset(out, 0, sfnt);
	while (searchRange * 2 <= count) {
		searchRange *= 2;
		entrySelector++;
	}
	put32(out, flavor);
	put16(out + 4, count);
	put16(out + 6, searchRange * SFNT_RECORD);
	put16(out + 8, entrySelector);
	put16(out + 10, count * SFNT_RECORD - searchRange * SFNT_RECORD);
	{
		size_t at = SFNT_HEADER + (size_t)count * SFNT_RECORD, headAt = 0;

		for (unsigned i = 0; i < count; i++) {
			unsigned char *record = out + SFNT_HEADER + (size_t)i * SFNT_RECORD, *table = out + at;

			memcpy(table, tables[i].data, tables[i].dataLength);
			if (tables[i].tag == TAG_HEAD) {
				headAt = at;
				put32(table + HEAD_CHECKSUM_ADJUSTMENT, 0);
				if (glyfTable && glyfTable->transformed)
					put16(table + HEAD_INDEX_TO_LOC_FORMAT, indexFormat);
			}
			put32(record, tables[i].tag);
			put32(record + 4, checksum(table, tables[i].dataLength));
			put32(record + 8, (uint32_t)at);
			put32(record + 12, (uint32_t)tables[i].dataLength);
			at += padded(tables[i].dataLength);
		}
		put32(out + headAt + HEAD_CHECKSUM_ADJUSTMENT, CHECKSUM_MAGIC - checksum(out, sfnt));
	}
	*outSize = sfnt;
fail:
	SX_Free(tables);
	SX_Free(stream);
	SX_Free(glyf.p);
	SX_Free(loca.p);
	SX_Free(hmtx.p);
	SX_Free(xMins);
	return out;
}
