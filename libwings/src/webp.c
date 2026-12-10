/*
 * webp.c -- WebP pictures decoded natively (webpP.h)
 *
 * The container of RFC 9649 (2): a RIFF file of chunks, simple (one
 * VP8 or VP8L chunk) or extended (VP8X: the canvas size; ALPH: the alpha
 * of a lossy picture, raw or lossless, unfiltered by its horizontal,
 * vertical or gradient filter; ANIM and ANMF: an animation, of which the
 * first frame is shown, placed on a transparent canvas).
 *
 * The lossless format (RFC 9649, 3): canonical prefix codes read with
 * their code length codes, the meta prefix codes of an entropy image,
 * literals, LZ77 backward references through the distance map and a
 * color cache; then the predictor, color, subtract green and color
 * indexing transforms undone in the reverse order.
 *
 * The lossy format (RFC 6386, a VP8 key frame): the boolean entropy
 * decoder, the frame header (segmentation, loop filter, quantizers,
 * token probability updates), the modes of each macroblock, the DCT
 * tokens of its blocks from their partitions, dequantized; the inverse
 * WHT and DCT exactly as the reference gives them; intra prediction of
 * 16x16, 4x4 and 8x8 chroma blocks from the reconstructed pixels around
 * them (127 above the frame, 129 to its left); then the normal or simple
 * loop filter over the whole frame, macroblock by macroblock in raster
 * order. Its YCbCr 4:2:0 is made RGB by the matrix of ITU-R BT.601 (studio
 * range), each chroma sample interpolated between its neighbours.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"
#include "webpP.h"
#include "prefixP.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* the largest canvas decoded: a few bytes of header may ask for gigapixels */
#define MAX_PIXELS ((size_t)1 << 28)
#define CHUNK_HEADER 8
#define VP8X_SIZE 10
#define ANMF_HEADER 16
#define VP8L_SIGNATURE 0x2f
#define VP8L_HEADER 5
#define VP8_KEY_HEADER 10	/* the frame tag (3 bytes), the start code (3) and the dimensions (4) */

/* ------------------------------------------------------------------ */
/* Little-endian fields                                               */
/* ------------------------------------------------------------------ */

static unsigned get16(const unsigned char *p)
{
	return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static unsigned long get24(const unsigned char *p)
{
	return (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16;
}

static unsigned long get32(const unsigned char *p)
{
	return get24(p) | (unsigned long)p[3] << 24;
}

/* ------------------------------------------------------------------ */
/* The lossless format (RFC 9649, 3)                                  */
/* ------------------------------------------------------------------ */

/* a prefix code of an alphabet read (3.7.2.1); 0 when it is broken */
static int readCode(W_BitReader *br, W_PrefixCode *c, int alphabet)
{
	unsigned char *lengths = calloc((size_t)alphabet, 1);
	int ok = 0;

	if (lengths == NULL)
		return 0;
	if (W_ReadBits(br, 1)) {
		/* simple: one or two symbols */
		int symbols = (int)W_ReadBits(br, 1) + 1, first = (int)W_ReadBits(br, 1 + 7 * (int)W_ReadBits(br, 1));

		if (first < alphabet)
			lengths[first] = 1;
		if (symbols == 2) {
			int second = (int)W_ReadBits(br, 8);

			if (second < alphabet)
				lengths[second] = 1;
		}
		ok = 1;
	} else {
		unsigned char codeLengths[19] = { 0 };
		W_PrefixCode lengthCode = { .sorted = NULL };
		int count = 4 + (int)W_ReadBits(br, 4), maxSymbol = alphabet, previous = 8;

		for (int i = 0; i < count; i++)
			codeLengths[W_VP8LCodeLengthOrder[i]] = (unsigned char)W_ReadBits(br, 3);
		if (W_ReadBits(br, 1)) {
			int bits = 2 + 2 * (int)W_ReadBits(br, 3);

			maxSymbol = 2 + (int)W_ReadBits(br, bits);
		}
		ok = maxSymbol <= alphabet && W_BuildPrefixCode(&lengthCode, codeLengths, 19);
		for (int s = 0; ok && s < alphabet && maxSymbol-- > 0;) {
			int l = W_ReadSymbol(br, &lengthCode), repeat, value;

			if (l < 16) {
				lengths[s++] = (unsigned char)l;
				if (l)
					previous = l;
				continue;
			}
			repeat = l == 16 ? 3 + (int)W_ReadBits(br, 2) : l == 17 ? 3 + (int)W_ReadBits(br, 3) : 11 + (int)W_ReadBits(br, 7);
			value = l == 16 ? previous : 0;
			if (s + repeat > alphabet) {
				ok = 0;
				break;
			}
			while (repeat-- > 0)
				lengths[s++] = (unsigned char)value;
		}
		W_FreePrefixCode(&lengthCode);
	}
	ok = ok && !br->failed && W_BuildPrefixCode(c, lengths, alphabet);
	free(lengths);
	return ok;
}

/* the five codes of a group: green (with lengths and the cache), red, blue, alpha, distance */
#define GROUP_CODES 5
#define LITERALS 256
#define LENGTH_PREFIXES 24
#define DISTANCE_PREFIXES 40
#define DISTANCE_MAP_CODES 120
#define CACHE_MULTIPLIER 0x1e35a7bdu
#define CACHE_MAX_BITS 11

typedef struct {
	W_PrefixCode codes[GROUP_CODES];
} Group;

static void freeGroups(Group *groups, int count)
{
	for (int g = 0; g < count; g++)
		for (int k = 0; k < GROUP_CODES; k++)
			W_FreePrefixCode(&groups[g].codes[k]);
	free(groups);
}

/* an LZ77 length or distance from its prefix (3.6.2.2) */
static unsigned prefixValue(W_BitReader *br, int prefix)
{
	int extra;

	if (prefix < 4)
		return (unsigned)prefix + 1;
	extra = (prefix - 2) >> 1;
	return ((2u + (unsigned)(prefix & 1)) << extra) + W_ReadBits(br, extra) + 1;
}

static int decodeImage(W_BitReader *br, int width, int height, int main, uint32_t **out);

/*
 * The pixels of an entropy-coded image (3.6, 3.7): its color cache, its
 * meta prefix codes when it is the ARGB image (main), its groups of
 * codes, then its pixels; 0 when the stream is broken.
 */
static int decodePixels(W_BitReader *br, int width, int height, int main, uint32_t *pixels)
{
	int cacheBits = 0, prefixBits = 0, groupCount = 1, groupsWidth = 1, ok = 1;
	uint32_t *meta = NULL, *cache = NULL;
	Group *groups;
	size_t total = (size_t)width * (size_t)height;

	if (W_ReadBits(br, 1)) {
		cacheBits = (int)W_ReadBits(br, 4);
		if (cacheBits < 1 || cacheBits > CACHE_MAX_BITS)
			return 0;
		cache = calloc((size_t)1 << cacheBits, sizeof(uint32_t));
		if (cache == NULL)
			return 0;
	}
	if (main && W_ReadBits(br, 1)) {
		int gw, gh;

		prefixBits = (int)W_ReadBits(br, 3) + 2;
		gw = (width + (1 << prefixBits) - 1) >> prefixBits;
		gh = (height + (1 << prefixBits) - 1) >> prefixBits;
		if (!decodeImage(br, gw, gh, 0, &meta)) {
			free(cache);
			return 0;
		}
		groupsWidth = gw;
		for (size_t i = 0; i < (size_t)gw * (size_t)gh; i++) {
			int g = (int)((meta[i] >> 8) & 0xffff);

			if (g + 1 > groupCount)
				groupCount = g + 1;
		}
	}
	groups = calloc((size_t)groupCount, sizeof(Group));
	if (groups == NULL) {
		free(meta);
		free(cache);
		return 0;
	}
	for (int g = 0; g < groupCount && ok; g++) {
		int alphabets[GROUP_CODES] = { LITERALS + LENGTH_PREFIXES + (cache ? 1 << cacheBits : 0), LITERALS,
			LITERALS, LITERALS, DISTANCE_PREFIXES };

		for (int k = 0; k < GROUP_CODES && ok; k++)
			ok = readCode(br, &groups[g].codes[k], alphabets[k]);
	}
	for (size_t at = 0; ok && at < total;) {
		int x = (int)(at % (size_t)width), y = (int)(at / (size_t)width);
		const Group *group = &groups[meta ? (meta[(size_t)(y >> prefixBits) * (size_t)groupsWidth
						     + (size_t)(x >> prefixBits)] >> 8) & 0xffff : 0];
		int s = W_ReadSymbol(br, &group->codes[0]);

		if (br->failed) {
			ok = 0;
			break;
		}
		if (s < LITERALS) {
			uint32_t red = (uint32_t)W_ReadSymbol(br, &group->codes[1]);
			uint32_t blue = (uint32_t)W_ReadSymbol(br, &group->codes[2]);
			uint32_t alpha = (uint32_t)W_ReadSymbol(br, &group->codes[3]);

			pixels[at] = alpha << 24 | red << 16 | (uint32_t)s << 8 | blue;
			if (cache)
				cache[(CACHE_MULTIPLIER * pixels[at]) >> (32 - cacheBits)] = pixels[at];
			at++;
		} else if (s < LITERALS + LENGTH_PREFIXES) {
			unsigned length = prefixValue(br, s - LITERALS), code, distance;
			int d = W_ReadSymbol(br, &group->codes[4]);

			code = prefixValue(br, d);
			if (code > DISTANCE_MAP_CODES) {
				distance = code - DISTANCE_MAP_CODES;
			} else {
				long dist = W_VP8LDistanceMap[2 * (code - 1)]
					    + (long)W_VP8LDistanceMap[2 * (code - 1) + 1] * width;

				distance = dist < 1 ? 1 : (unsigned)dist;
			}
			if (distance > at || length > total - at) {
				ok = 0;
				break;
			}
			for (unsigned i = 0; i < length; i++, at++) {
				pixels[at] = pixels[at - distance];
				if (cache)
					cache[(CACHE_MULTIPLIER * pixels[at]) >> (32 - cacheBits)] = pixels[at];
			}
		} else {
			int index = s - LITERALS - LENGTH_PREFIXES;

			if (cache == NULL || index >= 1 << cacheBits) {
				ok = 0;
				break;
			}
			pixels[at] = cache[index];
			cache[(CACHE_MULTIPLIER * pixels[at]) >> (32 - cacheBits)] = pixels[at];
			at++;
		}
	}
	ok = ok && !br->failed;
	freeGroups(groups, groupCount);
	free(meta);
	free(cache);
	return ok;
}

static int decodeImage(W_BitReader *br, int width, int height, int main, uint32_t **out)
{
	size_t total = (size_t)width * (size_t)height;

	if (width < 1 || height < 1 || total > MAX_PIXELS)
		return 0;
	*out = malloc(total * sizeof(uint32_t));
	if (*out == NULL)
		return 0;
	if (!decodePixels(br, width, height, main, *out)) {
		free(*out);
		*out = NULL;
		return 0;
	}
	return 1;
}

/* the transforms (3.5) */
enum { TransformPredictor, TransformColor, TransformSubtractGreen, TransformColorIndexing };

typedef struct {
	int type, bits;
	int width;		/* the image's width before it (the color indexing one narrows the rest) */
	uint32_t *data;		/* the subimage, or the color table */
	int size;		/* the color table's */
} Transform;

static uint32_t addPixels(uint32_t a, uint32_t b)
{
	return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) | (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu);
}

static uint32_t average2(uint32_t a, uint32_t b)
{
	uint32_t r = 0;

	for (int s = 0; s < 32; s += 8)
		r |= ((((a >> s) & 0xff) + ((b >> s) & 0xff)) / 2) << s;
	return r;
}

static int clampByte(int v)
{
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

static uint32_t selectPredictor(uint32_t l, uint32_t t, uint32_t tl)
{
	int pl = 0, pt = 0;

	for (int s = 0; s < 32; s += 8) {
		int p = (int)((l >> s) & 0xff) + (int)((t >> s) & 0xff) - (int)((tl >> s) & 0xff);

		pl += abs(p - (int)((l >> s) & 0xff));
		pt += abs(p - (int)((t >> s) & 0xff));
	}
	return pl < pt ? l : t;
}

static uint32_t clampAddSubtractFull(uint32_t a, uint32_t b, uint32_t c)
{
	uint32_t r = 0;

	for (int s = 0; s < 32; s += 8)
		r |= (uint32_t)clampByte((int)((a >> s) & 0xff) + (int)((b >> s) & 0xff) - (int)((c >> s) & 0xff)) << s;
	return r;
}

static uint32_t clampAddSubtractHalf(uint32_t a, uint32_t b)
{
	uint32_t r = 0;

	for (int s = 0; s < 32; s += 8) {
		int x = (int)((a >> s) & 0xff), y = (int)((b >> s) & 0xff);

		r |= (uint32_t)clampByte(x + (x - y) / 2) << s;
	}
	return r;
}

static uint32_t predict(int mode, uint32_t l, uint32_t t, uint32_t tr, uint32_t tl)
{
	switch (mode) {
	case 0: return 0xff000000u;
	case 1: return l;
	case 2: return t;
	case 3: return tr;
	case 4: return tl;
	case 5: return average2(average2(l, tr), t);
	case 6: return average2(l, tl);
	case 7: return average2(l, t);
	case 8: return average2(tl, t);
	case 9: return average2(t, tr);
	case 10: return average2(average2(l, tl), average2(t, tr));
	case 11: return selectPredictor(l, t, tl);
	case 12: return clampAddSubtractFull(l, t, tl);
	case 13: return clampAddSubtractHalf(average2(l, t), tl);
	default: return 0;	/* 14 and 15: invalid, taken as nothing added */
	}
}

static int8_t signedByte(uint32_t v)
{
	return (int8_t)(v & 0xff);
}

static int colorDelta(int8_t t, int8_t c)
{
	return ((int)t * (int)c) >> 5;
}

static void undoTransform(const Transform *t, uint32_t *pixels, int height, uint32_t **narrow)
{
	int width = t->width, blocksWide = t->data && t->type != TransformColorIndexing
					      ? (width + (1 << t->bits) - 1) >> t->bits : 0;

	switch (t->type) {
	case TransformPredictor:
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++) {
				uint32_t *p = &pixels[(size_t)y * (size_t)width + (size_t)x], pred;

				if (x == 0 && y == 0) {
					pred = 0xff000000u;
				} else if (y == 0) {
					pred = p[-1];
				} else if (x == 0) {
					pred = p[-width];
				} else {
					int mode = (int)((t->data[(size_t)(y >> t->bits) * (size_t)blocksWide
								  + (size_t)(x >> t->bits)] >> 8) & 0xf);
					/* on the rightmost column the top-right is the leftmost pixel of the row */
					uint32_t tr = x == width - 1 ? pixels[(size_t)y * (size_t)width] : p[-width + 1];

					pred = predict(mode, p[-1], p[-width], tr, p[-width - 1]);
				}
				*p = addPixels(*p, pred);
			}
		break;
	case TransformColor:
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++) {
				uint32_t *p = &pixels[(size_t)y * (size_t)width + (size_t)x];
				uint32_t e = t->data[(size_t)(y >> t->bits) * (size_t)blocksWide + (size_t)(x >> t->bits)];
				int8_t greenToRed = signedByte(e), greenToBlue = signedByte(e >> 8), redToBlue = signedByte(e >> 16);
				int8_t green = signedByte(*p >> 8);
				int red = (int)((*p >> 16) & 0xff) + colorDelta(greenToRed, green);
				int blue = (int)(*p & 0xff) + colorDelta(greenToBlue, green);

				blue += colorDelta(redToBlue, signedByte((uint32_t)red));
				*p = (*p & 0xff00ff00u) | (uint32_t)(red & 0xff) << 16 | (uint32_t)(blue & 0xff);
			}
		break;
	case TransformSubtractGreen:
		for (size_t i = 0; i < (size_t)width * (size_t)height; i++) {
			uint32_t g = (pixels[i] >> 8) & 0xff;

			pixels[i] = (pixels[i] & 0xff00ff00u) | ((((pixels[i] >> 16) + g) & 0xff) << 16)
				    | ((pixels[i] + g) & 0xff);
		}
		break;
	case TransformColorIndexing: {
		/* from the packed width to the full one: a new array */
		int packed = (width + (1 << t->bits) - 1) >> t->bits, perPixel = 1 << t->bits;
		int bitsEach = 8 >> t->bits;
		uint32_t *full = malloc((size_t)width * (size_t)height * sizeof(uint32_t));

		if (full == NULL) {
			*narrow = NULL;
			return;
		}
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++) {
				uint32_t v = pixels[(size_t)y * (size_t)packed + (size_t)(x / perPixel)];
				unsigned index = (v >> 8) & 0xff;

				if (t->bits)
					index = (index >> ((x % perPixel) * bitsEach)) & ((1u << bitsEach) - 1);
				full[(size_t)y * (size_t)width + (size_t)x] = (int)index < t->size ? t->data[index] : 0;
			}
		*narrow = full;
		break;
	}
	}
}

/* a lossless image stream (3.8): its transforms, its pixels, the transforms undone; ARGB pixels or NULL */
static uint32_t *decodeLossless(const unsigned char *data, size_t size, int width, int height)
{
	W_BitReader br = { data, size, 0, 0, 0, 0 };
	Transform transforms[4];
	int count = 0, codedWidth = width, ok = 1, seen = 0;
	uint32_t *pixels = NULL;

	while (ok && W_ReadBits(&br, 1)) {
		Transform *t = &transforms[count];
		int type = (int)W_ReadBits(&br, 2);

		if (seen & (1 << type) || count == 4) {
			ok = 0;	/* each at most once */
			break;
		}
		seen |= 1 << type;
		memset(t, 0, sizeof(*t));
		t->type = type;
		t->width = codedWidth;
		if (type == TransformPredictor || type == TransformColor) {
			t->bits = (int)W_ReadBits(&br, 3) + 2;
			ok = decodeImage(&br, (codedWidth + (1 << t->bits) - 1) >> t->bits,
					 (height + (1 << t->bits) - 1) >> t->bits, 0, &t->data);
		} else if (type == TransformColorIndexing) {
			t->size = (int)W_ReadBits(&br, 8) + 1;
			ok = decodeImage(&br, t->size, 1, 0, &t->data);
			/* the table is coded by differences */
			for (int i = 1; ok && i < t->size; i++)
				t->data[i] = addPixels(t->data[i], t->data[i - 1]);
			t->bits = t->size <= 2 ? 3 : t->size <= 4 ? 2 : t->size <= 16 ? 1 : 0;
			codedWidth = (codedWidth + (1 << t->bits) - 1) >> t->bits;
		}
		count++;
	}
	if (ok)
		ok = decodeImage(&br, codedWidth, height, 1, &pixels);
	for (int i = count - 1; ok && i >= 0; i--) {
		uint32_t *full = NULL;

		undoTransform(&transforms[i], pixels, height, &full);
		if (transforms[i].type == TransformColorIndexing) {
			free(pixels);
			pixels = full;
			ok = full != NULL;
		}
	}
	for (int i = 0; i < count; i++)
		free(transforms[i].data);
	if (!ok) {
		free(pixels);
		return NULL;
	}
	return pixels;
}

/* ------------------------------------------------------------------ */
/* The lossy format: a VP8 key frame (RFC 6386)                       */
/* ------------------------------------------------------------------ */

/* the boolean entropy decoder (7.3) */
typedef struct {
	const unsigned char *at, *end;
	unsigned value;
	unsigned range;
	int bitCount;
} BoolDecoder;

static unsigned nextByte(BoolDecoder *d)
{
	return d->at < d->end ? *d->at++ : 0;	/* past the end: zeros, as the reference reads them */
}

static void boolInit(BoolDecoder *d, const unsigned char *data, size_t size)
{
	d->at = data;
	d->end = data + size;
	d->value = nextByte(d) << 8;
	d->value |= nextByte(d);
	d->range = 255;
	d->bitCount = 0;
}

static int readBool(BoolDecoder *d, int probability)
{
	unsigned split = 1 + (((d->range - 1) * (unsigned)probability) >> 8), bigSplit = split << 8;
	int bit;

	if (d->value >= bigSplit) {
		bit = 1;
		d->range -= split;
		d->value -= bigSplit;
	} else {
		bit = 0;
		d->range = split;
	}
	while (d->range < 128) {
		d->value <<= 1;
		d->range <<= 1;
		if (++d->bitCount == 8) {
			d->bitCount = 0;
			d->value |= nextByte(d);
		}
	}
	return bit;
}

#define EVEN 128		/* the probability of a literal bit */

static int readLiteral(BoolDecoder *d, int n)
{
	int v = 0;

	while (n-- > 0)
		v = v << 1 | readBool(d, EVEN);
	return v;
}

/* a magnitude of n bits and its sign */
static int readSigned(BoolDecoder *d, int n)
{
	int v = readLiteral(d, n);

	return readBool(d, EVEN) ? -v : v;
}

/* a flag, then (when set) a signed value of n bits; 0 without it */
static int readOptionalSigned(BoolDecoder *d, int n)
{
	return readBool(d, EVEN) ? readSigned(d, n) : 0;
}

/* a value read along a tree (8.1): from node start, probabilities by half the node index */
static int readTree(BoolDecoder *d, const signed char *tree, const unsigned char *probs, int start)
{
	int i = start;

	while ((i = tree[i + readBool(d, probs[i >> 1])]) > 0)
		;
	return -i;
}

/* the modes (11.2, 11.3) and their trees as the specification gives them */
enum { DC_PRED, V_PRED, H_PRED, TM_PRED, B_PRED };
enum { B_DC_PRED, B_TM_PRED, B_VE_PRED, B_HE_PRED, B_LD_PRED, B_RD_PRED, B_VR_PRED, B_VL_PRED, B_HD_PRED, B_HU_PRED,
	B_MODES };
enum { DCT_0, DCT_1, DCT_2, DCT_3, DCT_4, DCT_CAT1, DCT_CAT2, DCT_CAT3, DCT_CAT4, DCT_CAT5, DCT_CAT6, DCT_EOB };

static const signed char yModeTree[8] = { -B_PRED, 2, 4, 6, -DC_PRED, -V_PRED, -H_PRED, -TM_PRED };
static const signed char uvModeTree[6] = { -DC_PRED, 2, -V_PRED, 4, -H_PRED, -TM_PRED };
static const signed char bModeTree[18] = { -B_DC_PRED, 2, -B_TM_PRED, 4, -B_VE_PRED, 6, 8, 12, -B_HE_PRED, 10,
	-B_RD_PRED, -B_VR_PRED, -B_LD_PRED, 14, -B_VL_PRED, 16, -B_HD_PRED, -B_HU_PRED };
static const signed char segmentTree[6] = { 2, 4, -0, -1, -2, -3 };
static const signed char coeffTree[22] = { -DCT_EOB, 2, -DCT_0, 4, -DCT_1, 6, 8, 12, -DCT_2, 10, -DCT_3, -DCT_4, 14,
	16, -DCT_CAT1, -DCT_CAT2, 18, 20, -DCT_CAT3, -DCT_CAT4, -DCT_CAT5, -DCT_CAT6 };
/* the smallest value of each category (13.2) and the probabilities of its extra bits */
static const int categoryBase[6] = { 5, 7, 11, 19, 35, 67 };
static const unsigned char *const categoryProbs[6] = { W_VP8Cat1, W_VP8Cat2, W_VP8Cat3, W_VP8Cat4, W_VP8Cat5,
	W_VP8Cat6 };

/* the 4x4 subblock mode a whole-macroblock mode stands for in the contexts of its neighbours (11.3) */
static int impliedSubblockMode(int mode)
{
	return mode == V_PRED ? B_VE_PRED : mode == H_PRED ? B_HE_PRED : mode == TM_PRED ? B_TM_PRED : B_DC_PRED;
}

#define SEGMENTS 4
#define MAX_PARTITIONS 8
#define PLANES 4		/* of the token probabilities: Y after Y2, Y2, chroma, Y with its DC */
#define BANDS 8
#define CONTEXTS 3
#define NODES 11
#define MAX_Q 127
#define MAX_LEVEL 63
#define Y2_AC_MIN 8		/* 14.1: the smallest Y2 AC step */
#define UV_DC_MAX 132		/* ... the largest chroma DC step */
/* the hev thresholds of a key frame (15.4): the filter levels from which they are 2 and 1 */
#define HEV_TWO_FROM 40
#define HEV_ONE_FROM 15
#define MB 16			/* a macroblock: 16 luma pixels square, 8 of each chroma */
#define MB_UV 8
/* the out-of-frame pixels (12.2): above the frame, to its left */
#define ABOVE_EDGE 127
#define LEFT_EDGE 129
/* the nonzero contexts kept for each side: 4 Y, 2 U, 2 V, the Y2 */
#define NZ_Y2 8
#define NZ_COUNT 9

typedef struct {
	int width, height, mbWide, mbHigh;
	int segmentation, updateMap, absoluteSegments;
	int segmentQuant[SEGMENTS], segmentLevel[SEGMENTS];
	unsigned char segmentProbs[3];
	int simpleFilter, level, sharpness;
	int deltasOn, refDelta, modeDelta;	/* intra frame: the reference delta and the B_PRED mode delta */
	int partitions;
	BoolDecoder parts[MAX_PARTITIONS];
	unsigned char probs[PLANES * BANDS * CONTEXTS * NODES];
	int skipOn, skipProb;
	int dq[SEGMENTS][6];	/* Y DC, Y AC, Y2 DC, Y2 AC, UV DC, UV AC */
	unsigned char *y, *u, *v;
	int yStride, uvStride;
	/* each macroblock, for the loop filter: its level, whether it filters its inner edges */
	unsigned char *mbLevel, *mbInner;
} VP8;

static int clampQ(int q)
{
	return q < 0 ? 0 : q > MAX_Q ? MAX_Q : q;
}

/* the frame header (9.2 to 9.11, 19.2) from the first partition; 0 when it is not one this reads */
static int readHeader(VP8 *f, BoolDecoder *d)
{
	int yac, deltas[5];

	readLiteral(d, 1);	/* color space: one is defined */
	readLiteral(d, 1);	/* clamping type: the pixels are always clamped here */
	f->segmentation = readLiteral(d, 1);
	if (f->segmentation) {
		f->updateMap = readLiteral(d, 1);
		if (readLiteral(d, 1)) {
			f->absoluteSegments = readLiteral(d, 1);
			for (int i = 0; i < SEGMENTS; i++)
				f->segmentQuant[i] = readOptionalSigned(d, 7);
			for (int i = 0; i < SEGMENTS; i++)
				f->segmentLevel[i] = readOptionalSigned(d, 6);
		}
		if (f->updateMap)
			for (int i = 0; i < 3; i++)
				f->segmentProbs[i] = (unsigned char)(readLiteral(d, 1) ? readLiteral(d, 8) : 255);
	}
	f->simpleFilter = readLiteral(d, 1);
	f->level = readLiteral(d, 6);
	f->sharpness = readLiteral(d, 3);
	f->deltasOn = readLiteral(d, 1);
	if (f->deltasOn && readLiteral(d, 1)) {
		int ref[4], mode[4];

		for (int i = 0; i < 4; i++)
			ref[i] = readOptionalSigned(d, 6);
		for (int i = 0; i < 4; i++)
			mode[i] = readOptionalSigned(d, 6);
		f->refDelta = ref[0];	/* the intra frame's */
		f->modeDelta = mode[0];	/* B_PRED's */
	}
	f->partitions = 1 << readLiteral(d, 2);
	yac = readLiteral(d, 7);
	for (int i = 0; i < 5; i++)
		deltas[i] = readOptionalSigned(d, 4);	/* Y DC, Y2 DC, Y2 AC, UV DC, UV AC */
	for (int s = 0; s < SEGMENTS; s++) {
		int q = f->segmentation ? (f->absoluteSegments ? f->segmentQuant[s] : yac + f->segmentQuant[s]) : yac;
		int *dq = f->dq[s];

		dq[0] = W_VP8DCQuant[clampQ(q + deltas[0])];
		dq[1] = W_VP8ACQuant[clampQ(q)];
		dq[2] = W_VP8DCQuant[clampQ(q + deltas[1])] * 2;
		dq[3] = W_VP8ACQuant[clampQ(q + deltas[2])] * 155 / 100;
		if (dq[3] < Y2_AC_MIN)
			dq[3] = Y2_AC_MIN;
		dq[4] = W_VP8DCQuant[clampQ(q + deltas[3])];
		if (dq[4] > UV_DC_MAX)
			dq[4] = UV_DC_MAX;
		dq[5] = W_VP8ACQuant[clampQ(q + deltas[4])];
	}
	readLiteral(d, 1);	/* refresh entropy probs: one frame */
	memcpy(f->probs, W_VP8DefaultCoeffProbs, sizeof(f->probs));
	for (size_t i = 0; i < sizeof(f->probs); i++)
		if (readBool(d, W_VP8CoeffUpdateProbs[i]))
			f->probs[i] = (unsigned char)readLiteral(d, 8);
	f->skipOn = readLiteral(d, 1);
	f->skipProb = f->skipOn ? readLiteral(d, 8) : 0;
	return 1;
}

/*
 * The tokens of a block (13): its coefficients dequantized into out (in
 * raster order) from position first. The nonzero state for the contexts
 * of the blocks after it: whether it went past its first position.
 */
static int readCoefficients(BoolDecoder *d, const unsigned char *probs, int context, int first, int dcStep, int acStep,
			    int out[16])
{
	int i = first, zero = 0;

	for (; i < 16; i++) {
		const unsigned char *p = probs + ((size_t)W_VP8CoeffBands[i] * CONTEXTS + (size_t)context) * NODES;
		int token = readTree(d, coeffTree, p, zero ? 2 : 0), value;

		if (token == DCT_EOB)
			break;
		zero = token == DCT_0;
		if (zero) {
			context = 0;
			continue;
		}
		if (token >= DCT_CAT1) {
			const unsigned char *cat = categoryProbs[token - DCT_CAT1];
			int extra = 0;

			for (int k = 0; cat[k]; k++)
				extra = extra + extra + readBool(d, cat[k]);
			value = categoryBase[token - DCT_CAT1] + extra;
		} else {
			value = token;	/* DCT_1 to DCT_4 */
		}
		context = value > 1 ? 2 : 1;
		if (readBool(d, EVEN))
			value = -value;
		/* kept in 16 bits, as the reference keeps the dequantized coefficients (14.3, 14.4) */
		out[W_VP8Zigzag[i]] = (int16_t)(value * (i > 0 ? acStep : dcStep));
	}
	return i > first;
}

/* the inverse WHT (14.3), exactly as the reference: its input, intermediate and output signals in 16 bits */
static void inverseWHT(const int in[16], int out[16])
{
	int t[16];

	for (int i = 0; i < 4; i++) {
		int a1 = in[i] + in[12 + i], b1 = in[4 + i] + in[8 + i], c1 = in[4 + i] - in[8 + i], d1 = in[i] - in[12 + i];

		t[i] = (int16_t)(a1 + b1);
		t[4 + i] = (int16_t)(c1 + d1);
		t[8 + i] = (int16_t)(a1 - b1);
		t[12 + i] = (int16_t)(d1 - c1);
	}
	for (int i = 0; i < 4; i++) {
		const int *r = t + 4 * i;
		int a1 = r[0] + r[3], b1 = r[1] + r[2], c1 = r[1] - r[2], d1 = r[0] - r[3];

		out[4 * i] = (int16_t)((a1 + b1 + 3) >> 3);
		out[4 * i + 1] = (int16_t)((c1 + d1 + 3) >> 3);
		out[4 * i + 2] = (int16_t)((a1 - b1 + 3) >> 3);
		out[4 * i + 3] = (int16_t)((d1 - c1 + 3) >> 3);
	}
}

/* the inverse DCT (14.4), exactly as the reference, its residue added to the predicted pixels at p */
#define COS_PI8_SQRT2_MINUS1 20091
#define SIN_PI8_SQRT2 35468

static unsigned char clampPixel(int v)
{
	return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void addInverseDCT(const int in[16], unsigned char *p, int stride)
{
	int t[16];

	for (int i = 0; i < 4; i++) {
		int a1 = in[i] + in[8 + i], b1 = in[i] - in[8 + i];
		int c1 = ((in[4 + i] * SIN_PI8_SQRT2) >> 16) - (in[12 + i] + ((in[12 + i] * COS_PI8_SQRT2_MINUS1) >> 16));
		int d1 = (in[4 + i] + ((in[4 + i] * COS_PI8_SQRT2_MINUS1) >> 16)) + ((in[12 + i] * SIN_PI8_SQRT2) >> 16);

		/* the intermediate signal in 16 bits too (14.4) */
		t[i] = (int16_t)(a1 + d1);
		t[12 + i] = (int16_t)(a1 - d1);
		t[4 + i] = (int16_t)(b1 + c1);
		t[8 + i] = (int16_t)(b1 - c1);
	}
	for (int i = 0; i < 4; i++) {
		const int *r = t + 4 * i;
		int a1 = r[0] + r[2], b1 = r[0] - r[2];
		int c1 = ((r[1] * SIN_PI8_SQRT2) >> 16) - (r[3] + ((r[3] * COS_PI8_SQRT2_MINUS1) >> 16));
		int d1 = (r[1] + ((r[1] * COS_PI8_SQRT2_MINUS1) >> 16)) + ((r[3] * SIN_PI8_SQRT2) >> 16);
		unsigned char *row = p + (size_t)i * (size_t)stride;

		row[0] = clampPixel(row[0] + ((a1 + d1 + 4) >> 3));
		row[3] = clampPixel(row[3] + ((a1 - d1 + 4) >> 3));
		row[1] = clampPixel(row[1] + ((b1 + c1 + 4) >> 3));
		row[2] = clampPixel(row[2] + ((b1 - c1 + 4) >> 3));
	}
}

/*
 * A whole block predicted (12.2): 16x16 luma or 8x8 chroma at p, by mode,
 * from the reconstructed pixels around it; above the frame 127, to its
 * left 129, the corner as the reference sets it. DC_PRED averages what
 * there is of the row above and the column to the left, 128 with none.
 */
static void predictBlock(unsigned char *p, int stride, int size, int mode, int haveAbove, int haveLeft)
{
	int above[MB], left[MB], corner, sum = 0, shift = size == MB ? 4 : 3;

	for (int i = 0; i < size; i++) {
		above[i] = haveAbove ? p[i - stride] : ABOVE_EDGE;
		left[i] = haveLeft ? p[(size_t)i * (size_t)stride - 1] : LEFT_EDGE;
	}
	corner = !haveAbove ? ABOVE_EDGE : !haveLeft ? LEFT_EDGE : p[-stride - 1];
	for (int r = 0; r < size; r++) {
		unsigned char *row = p + (size_t)r * (size_t)stride;

		for (int c = 0; c < size; c++) {
			int v;

			switch (mode) {
			case V_PRED:
				v = above[c];
				break;
			case H_PRED:
				v = left[r];
				break;
			case TM_PRED:
				v = clampPixel(left[r] + above[c] - corner);
				break;
			default:
				if (r == 0 && c == 0) {
					sum = 0;
					for (int i = 0; i < size; i++)
						sum += (haveAbove ? above[i] : 0) + (haveLeft ? left[i] : 0);
					sum = haveAbove && haveLeft ? (sum + size) >> (shift + 1)
					      : haveAbove || haveLeft ? (sum + size / 2) >> shift : 128;
				}
				v = sum;
				break;
			}
			row[c] = (unsigned char)v;
		}
	}
}

static int avg2(int x, int y)
{
	return (x + y + 1) >> 1;
}

static int avg3(int x, int y, int z)
{
	return (x + y + y + z + 2) >> 2;
}

/* a 4x4 subblock predicted (12.3): A[-1..7] the row above (A[-1] the corner, A[4..7] above-right), L[0..3] the left */
static void predictSubblock(unsigned char *p, int stride, int mode, const int *A, const int *L)
{
	int B[4][4], E[9];

	E[0] = L[3], E[1] = L[2], E[2] = L[1], E[3] = L[0], E[4] = A[-1];
	E[5] = A[0], E[6] = A[1], E[7] = A[2], E[8] = A[3];
#define AVG3P(q) avg3((q)[-1], (q)[0], (q)[1])
#define AVG2P(q) avg2((q)[0], (q)[1])
	switch (mode) {
	case B_DC_PRED: {
		int v = 4;

		for (int i = 0; i < 4; i++)
			v += A[i] + L[i];
		v >>= 3;
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 4; c++)
				B[r][c] = v;
		break;
	}
	case B_TM_PRED:
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 4; c++)
				B[r][c] = clampPixel(L[r] + A[c] - A[-1]);
		break;
	case B_VE_PRED:
		for (int c = 0; c < 4; c++)
			B[0][c] = B[1][c] = B[2][c] = B[3][c] = AVG3P(A + c);
		break;
	case B_HE_PRED: {
		/* L[-1] is the corner */
		int left[5] = { A[-1], L[0], L[1], L[2], L[3] };

		for (int r = 0; r < 3; r++)
			B[r][0] = B[r][1] = B[r][2] = B[r][3] = AVG3P(left + 1 + r);
		B[3][0] = B[3][1] = B[3][2] = B[3][3] = avg3(L[2], L[3], L[3]);
		break;
	}
	case B_LD_PRED:
		B[0][0] = AVG3P(A + 1);
		B[0][1] = B[1][0] = AVG3P(A + 2);
		B[0][2] = B[1][1] = B[2][0] = AVG3P(A + 3);
		B[0][3] = B[1][2] = B[2][1] = B[3][0] = AVG3P(A + 4);
		B[1][3] = B[2][2] = B[3][1] = AVG3P(A + 5);
		B[2][3] = B[3][2] = AVG3P(A + 6);
		B[3][3] = avg3(A[6], A[7], A[7]);
		break;
	case B_RD_PRED:
		B[3][0] = AVG3P(E + 1);
		B[3][1] = B[2][0] = AVG3P(E + 2);
		B[3][2] = B[2][1] = B[1][0] = AVG3P(E + 3);
		B[3][3] = B[2][2] = B[1][1] = B[0][0] = AVG3P(E + 4);
		B[2][3] = B[1][2] = B[0][1] = AVG3P(E + 5);
		B[1][3] = B[0][2] = AVG3P(E + 6);
		B[0][3] = AVG3P(E + 7);
		break;
	case B_VR_PRED:
		B[3][0] = AVG3P(E + 2);
		B[2][0] = AVG3P(E + 3);
		B[3][1] = B[1][0] = AVG3P(E + 4);
		B[2][1] = B[0][0] = AVG2P(E + 4);
		B[3][2] = B[1][1] = AVG3P(E + 5);
		B[2][2] = B[0][1] = AVG2P(E + 5);
		B[3][3] = B[1][2] = AVG3P(E + 6);
		B[2][3] = B[0][2] = AVG2P(E + 6);
		B[1][3] = AVG3P(E + 7);
		B[0][3] = AVG2P(E + 7);
		break;
	case B_VL_PRED:
		B[0][0] = AVG2P(A);
		B[1][0] = AVG3P(A + 1);
		B[2][0] = B[0][1] = AVG2P(A + 1);
		B[1][1] = B[3][0] = AVG3P(A + 2);
		B[2][1] = B[0][2] = AVG2P(A + 2);
		B[3][1] = B[1][2] = AVG3P(A + 3);
		B[2][2] = B[0][3] = AVG2P(A + 3);
		B[3][2] = B[1][3] = AVG3P(A + 4);
		B[2][3] = AVG3P(A + 5);
		B[3][3] = AVG3P(A + 6);
		break;
	case B_HD_PRED:
		B[3][0] = AVG2P(E);
		B[3][1] = AVG3P(E + 1);
		B[2][0] = B[3][2] = AVG2P(E + 1);
		B[2][1] = B[3][3] = AVG3P(E + 2);
		B[2][2] = B[1][0] = AVG2P(E + 2);
		B[2][3] = B[1][1] = AVG3P(E + 3);
		B[1][2] = B[0][0] = AVG2P(E + 3);
		B[1][3] = B[0][1] = AVG3P(E + 4);
		B[0][2] = AVG3P(E + 5);
		B[0][3] = AVG3P(E + 6);
		break;
	default:	/* B_HU_PRED */
		B[0][0] = AVG2P(L);
		B[0][1] = AVG3P(L + 1);
		B[0][2] = B[1][0] = AVG2P(L + 1);
		B[0][3] = B[1][1] = AVG3P(L + 2);
		B[1][2] = B[2][0] = AVG2P(L + 2);
		B[1][3] = B[2][1] = avg3(L[2], L[3], L[3]);
		B[2][2] = B[2][3] = B[3][0] = B[3][1] = B[3][2] = B[3][3] = L[3];
		break;
	}
#undef AVG3P
#undef AVG2P
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++)
			p[(size_t)r * (size_t)stride + (size_t)c] = (unsigned char)B[r][c];
}

/* the pixels around a luma subblock (12.3): A[0] the corner, A[1..8] above and above-right, L the left column */
static void subblockEdges(const VP8 *f, int mbx, int mby, int bx, int by, int A[9], int L[4])
{
	const unsigned char *y = f->y;
	int s = f->yStride, px = mbx * MB + bx * 4, py = mby * MB + by * 4;
	int *above = A + 1;

	if (py == 0) {
		for (int i = 0; i < 8; i++)
			above[i] = ABOVE_EDGE;
	} else {
		for (int i = 0; i < 4; i++)
			above[i] = y[(size_t)(py - 1) * (size_t)s + (size_t)(px + i)];
		for (int i = 4; i < 8; i++) {
			if (bx < 3) {
				above[i] = y[(size_t)(py - 1) * (size_t)s + (size_t)(px + i)];
			} else if (mby == 0) {
				above[i] = ABOVE_EDGE;	/* the top row of macroblocks: 127 to its right */
			} else {
				/* the right column of subblocks: the macroblock's above-right pixels, the last one of the row
				 * above repeated on the frame's right edge (12.3) */
				int ry = mby * MB - 1, rx = mbx < f->mbWide - 1 ? mbx * MB + MB + (i - 4) : mbx * MB + MB - 1;

				above[i] = y[(size_t)ry * (size_t)s + (size_t)rx];
			}
		}
	}
	A[0] = py == 0 ? ABOVE_EDGE : px == 0 ? LEFT_EDGE : y[(size_t)(py - 1) * (size_t)s + (size_t)(px - 1)];
	for (int r = 0; r < 4; r++)
		L[r] = px == 0 ? LEFT_EDGE : y[(size_t)(py + r) * (size_t)s + (size_t)(px - 1)];
}

static int anyCoefficient(const int c[16])
{
	for (int i = 0; i < 16; i++)
		if (c[i])
			return 1;
	return 0;
}

static int clampLevel(int level)
{
	return level < 0 ? 0 : level > MAX_LEVEL ? MAX_LEVEL : level;
}

/* the macroblocks: their modes from the first partition, their tokens from theirs, reconstructed unfiltered */
static int decodeMacroblocks(VP8 *f, BoolDecoder *hdr)
{
	size_t planeSize = (size_t)BANDS * CONTEXTS * NODES;	/* the probabilities of one plane */
	unsigned char *aboveModes = malloc((size_t)f->mbWide * 4), *aboveNz = calloc((size_t)f->mbWide, NZ_COUNT);
	unsigned char leftModes[4], leftNz[NZ_COUNT];

	if (aboveModes == NULL || aboveNz == NULL) {
		free(aboveModes);
		free(aboveNz);
		return 0;
	}
	memset(aboveModes, B_DC_PRED, (size_t)f->mbWide * 4);
	for (int mby = 0; mby < f->mbHigh; mby++) {
		BoolDecoder *t = &f->parts[mby & (f->partitions - 1)];

		memset(leftModes, B_DC_PRED, sizeof(leftModes));
		memset(leftNz, 0, sizeof(leftNz));
		for (int mbx = 0; mbx < f->mbWide; mbx++) {
			int seg = f->updateMap ? readTree(hdr, segmentTree, f->segmentProbs, 0) : 0;
			int skip = f->skipOn ? readBool(hdr, f->skipProb) : 0;
			int ymode = readTree(hdr, yModeTree, W_VP8KeyYModeProbs, 0), uvmode, modes[16], nonzero = 0;
			int coeffs[25][16];
			unsigned char *an = aboveNz + (size_t)mbx * NZ_COUNT;
			const int *dq = f->dq[seg];
			unsigned char *yp = f->y + (size_t)mby * MB * (size_t)f->yStride + (size_t)mbx * MB;
			size_t uvOffset = (size_t)mby * MB_UV * (size_t)f->uvStride + (size_t)mbx * MB_UV;
			int level;

			if (ymode == B_PRED) {
				for (int sb = 0; sb < 16; sb++) {
					int a = sb < 4 ? aboveModes[mbx * 4 + sb] : modes[sb - 4];
					int l = (sb & 3) == 0 ? leftModes[sb >> 2] : modes[sb - 1];

					modes[sb] = readTree(hdr, bModeTree, W_VP8KeyBModeProbs + (a * B_MODES + l) * (B_MODES - 1), 0);
				}
			} else {
				for (int sb = 0; sb < 16; sb++)
					modes[sb] = impliedSubblockMode(ymode);
			}
			for (int i = 0; i < 4; i++) {
				aboveModes[mbx * 4 + i] = (unsigned char)modes[12 + i];
				leftModes[i] = (unsigned char)modes[i * 4 + 3];
			}
			uvmode = readTree(hdr, uvModeTree, W_VP8KeyUVModeProbs, 0);

			/* the residue: the Y2 block, the 16 Y, the 4 U and the 4 V (13) */
			memset(coeffs, 0, sizeof(coeffs));
			if (!skip) {
				int first = 0;

				if (ymode != B_PRED) {
					int nz = readCoefficients(t, f->probs + 1 * planeSize, an[NZ_Y2] + leftNz[NZ_Y2], 0, dq[2],
								  dq[3], coeffs[24]);

					an[NZ_Y2] = leftNz[NZ_Y2] = (unsigned char)nz;
					nonzero |= nz;
					first = 1;
				}
				for (int by = 0; by < 4; by++)
					for (int bx = 0; bx < 4; bx++) {
						int nz = readCoefficients(t, f->probs + (first ? 0 : 3) * planeSize, an[bx] + leftNz[by],
									  first, dq[0], dq[1], coeffs[by * 4 + bx]);

						an[bx] = leftNz[by] = (unsigned char)nz;
						nonzero |= nz;
					}
				for (int c = 0; c < 2; c++)
					for (int by = 0; by < 2; by++)
						for (int bx = 0; bx < 2; bx++) {
							int k = 4 + c * 2;
							int nz = readCoefficients(t, f->probs + 2 * planeSize, an[k + bx] + leftNz[k + by], 0,
										  dq[4], dq[5], coeffs[16 + c * 4 + by * 2 + bx]);

							an[k + bx] = leftNz[k + by] = (unsigned char)nz;
							nonzero |= nz;
						}
			} else {
				memset(an, 0, NZ_Y2);
				memset(leftNz, 0, NZ_Y2);
				if (ymode != B_PRED)
					an[NZ_Y2] = leftNz[NZ_Y2] = 0;
			}

			/* luma */
			if (ymode != B_PRED) {
				predictBlock(yp, f->yStride, MB, ymode, mby > 0, mbx > 0);
				if (!skip) {
					int dc[16];

					inverseWHT(coeffs[24], dc);
					for (int b = 0; b < 16; b++)
						coeffs[b][0] = dc[b];
				}
				for (int b = 0; b < 16; b++)
					if (anyCoefficient(coeffs[b]))
						addInverseDCT(coeffs[b], yp + (size_t)(b >> 2) * 4 * (size_t)f->yStride + (size_t)(b & 3) * 4,
							      f->yStride);
			} else {
				for (int sb = 0; sb < 16; sb++) {
					int A[9], L[4];
					unsigned char *p = yp + (size_t)(sb >> 2) * 4 * (size_t)f->yStride + (size_t)(sb & 3) * 4;

					subblockEdges(f, mbx, mby, sb & 3, sb >> 2, A, L);
					predictSubblock(p, f->yStride, modes[sb], A + 1, L);
					if (anyCoefficient(coeffs[sb]))
						addInverseDCT(coeffs[sb], p, f->yStride);
				}
			}
			/* chroma */
			for (int c = 0; c < 2; c++) {
				unsigned char *p = (c ? f->v : f->u) + uvOffset;

				predictBlock(p, f->uvStride, MB_UV, uvmode, mby > 0, mbx > 0);
				for (int b = 0; b < 4; b++)
					if (anyCoefficient(coeffs[16 + c * 4 + b]))
						addInverseDCT(coeffs[16 + c * 4 + b],
							      p + (size_t)(b >> 1) * 4 * (size_t)f->uvStride + (size_t)(b & 1) * 4, f->uvStride);
			}
			/* its loop filter level (9.3, 9.6) and whether its inner edges are filtered (15.1) */
			level = f->level;
			if (f->segmentation)
				level = f->absoluteSegments ? f->segmentLevel[seg] : level + f->segmentLevel[seg];
			level = clampLevel(level);
			if (f->deltasOn) {
				level += f->refDelta;
				if (ymode == B_PRED)
					level += f->modeDelta;
				level = clampLevel(level);
			}
			f->mbLevel[(size_t)mby * (size_t)f->mbWide + (size_t)mbx] = (unsigned char)level;
			f->mbInner[(size_t)mby * (size_t)f->mbWide + (size_t)mbx] = (unsigned char)(ymode == B_PRED || nonzero);
		}
	}
	free(aboveModes);
	free(aboveNz);
	return 1;
}

/* ---- the loop filter (15) ---- */

static int clamp8(int v)
{
	return v < -128 ? -128 : v > 127 ? 127 : v;
}

static int u2s(int v)
{
	return v - 128;
}

static unsigned char s2u(int v)
{
	return (unsigned char)(clamp8(v) + 128);
}

/* p points at q0; step goes across the edge: p[-step] is p0, p[step] q1 */
static int commonAdjust(int useOuterTaps, unsigned char *p, int step)
{
	int p1 = u2s(p[-2 * step]), p0 = u2s(p[-step]), q0 = u2s(p[0]), q1 = u2s(p[step]);
	int a = clamp8((useOuterTaps ? clamp8(p1 - q1) : 0) + 3 * (q0 - p0));
	int b = clamp8(a + 3) >> 3;

	a = clamp8(a + 4) >> 3;
	p[0] = s2u(q0 - a);
	p[-step] = s2u(p0 + b);
	return a;
}

static int filterYes(int interior, int edge, const unsigned char *p, int step)
{
	int p3 = p[-4 * step], p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
	int q0 = p[0], q1 = p[step], q2 = p[2 * step], q3 = p[3 * step];

	return abs(p0 - q0) * 2 + abs(p1 - q1) / 2 <= edge && abs(p3 - p2) <= interior && abs(p2 - p1) <= interior
	       && abs(p1 - p0) <= interior && abs(q3 - q2) <= interior && abs(q2 - q1) <= interior
	       && abs(q1 - q0) <= interior;
}

static int highEdgeVariance(int threshold, const unsigned char *p, int step)
{
	return abs(p[-2 * step] - p[-step]) > threshold || abs(p[step] - p[0]) > threshold;
}

/* the segments along an edge: count of them, pitch apart; step across it */
static void simpleEdge(unsigned char *p, int step, int pitch, int count, int limit)
{
	for (int i = 0; i < count; i++, p += pitch)
		if (abs(p[-step] - p[0]) * 2 + abs(p[-2 * step] - p[step]) / 2 <= limit)
			commonAdjust(1, p, step);
}

static void subblockEdge(unsigned char *p, int step, int pitch, int count, int hev, int interior, int limit)
{
	for (int i = 0; i < count; i++, p += pitch) {
		if (filterYes(interior, limit, p, step)) {
			int p1 = u2s(p[-2 * step]), q1 = u2s(p[step]);
			int hv = highEdgeVariance(hev, p, step);
			int a = (commonAdjust(hv, p, step) + 1) >> 1;

			if (!hv) {
				p[step] = s2u(q1 - a);
				p[-2 * step] = s2u(p1 + a);
			}
		}
	}
}

static void macroblockEdge(unsigned char *p, int step, int pitch, int count, int hev, int interior, int limit)
{
	for (int i = 0; i < count; i++, p += pitch) {
		if (!filterYes(interior, limit, p, step))
			continue;
		if (!highEdgeVariance(hev, p, step)) {
			int p2 = u2s(p[-3 * step]), p1 = u2s(p[-2 * step]), p0 = u2s(p[-step]);
			int q0 = u2s(p[0]), q1 = u2s(p[step]), q2 = u2s(p[2 * step]);
			int w = clamp8(clamp8(p1 - q1) + 3 * (q0 - p0)), a;

			a = clamp8((27 * w + 63) >> 7);
			p[0] = s2u(q0 - a);
			p[-step] = s2u(p0 + a);
			a = clamp8((18 * w + 63) >> 7);
			p[step] = s2u(q1 - a);
			p[-2 * step] = s2u(p1 + a);
			a = clamp8((9 * w + 63) >> 7);
			p[2 * step] = s2u(q2 - a);
			p[-3 * step] = s2u(p2 + a);
		} else {
			commonAdjust(1, p, step);
		}
	}
}

/* the whole frame filtered, macroblock by macroblock in raster order (15.1): left edge, inner vertical, top, inner horizontal */
static void loopFilter(VP8 *f)
{
	for (int mby = 0; mby < f->mbHigh; mby++)
		for (int mbx = 0; mbx < f->mbWide; mbx++) {
			int level = f->mbLevel[(size_t)mby * (size_t)f->mbWide + (size_t)mbx];
			int inner = f->mbInner[(size_t)mby * (size_t)f->mbWide + (size_t)mbx], interior = level;
			int hev = level >= HEV_TWO_FROM ? 2 : level >= HEV_ONE_FROM ? 1 : 0;
			int mbLimit, subLimit, ys = f->yStride, uvs = f->uvStride;
			unsigned char *y = f->y + (size_t)mby * MB * (size_t)ys + (size_t)mbx * MB;
			unsigned char *u = f->u + (size_t)mby * MB_UV * (size_t)uvs + (size_t)mbx * MB_UV;
			unsigned char *v = f->v + (size_t)mby * MB_UV * (size_t)uvs + (size_t)mbx * MB_UV;

			if (level == 0)
				continue;
			if (f->sharpness) {
				interior >>= f->sharpness > 4 ? 2 : 1;
				if (interior > 9 - f->sharpness)
					interior = 9 - f->sharpness;
			}
			if (!interior)
				interior = 1;
			mbLimit = (level + 2) * 2 + interior;
			subLimit = level * 2 + interior;
			if (f->simpleFilter) {
				/* luma only */
				if (mbx > 0)
					simpleEdge(y, 1, ys, MB, mbLimit);
				if (inner)
					for (int x = 4; x < MB; x += 4)
						simpleEdge(y + x, 1, ys, MB, subLimit);
				if (mby > 0)
					simpleEdge(y, ys, 1, MB, mbLimit);
				if (inner)
					for (int r = 4; r < MB; r += 4)
						simpleEdge(y + (size_t)r * (size_t)ys, ys, 1, MB, subLimit);
				continue;
			}
			if (mbx > 0) {
				macroblockEdge(y, 1, ys, MB, hev, interior, mbLimit);
				macroblockEdge(u, 1, uvs, MB_UV, hev, interior, mbLimit);
				macroblockEdge(v, 1, uvs, MB_UV, hev, interior, mbLimit);
			}
			if (inner) {
				for (int x = 4; x < MB; x += 4)
					subblockEdge(y + x, 1, ys, MB, hev, interior, subLimit);
				subblockEdge(u + 4, 1, uvs, MB_UV, hev, interior, subLimit);
				subblockEdge(v + 4, 1, uvs, MB_UV, hev, interior, subLimit);
			}
			if (mby > 0) {
				macroblockEdge(y, ys, 1, MB, hev, interior, mbLimit);
				macroblockEdge(u, uvs, 1, MB_UV, hev, interior, mbLimit);
				macroblockEdge(v, uvs, 1, MB_UV, hev, interior, mbLimit);
			}
			if (inner) {
				for (int r = 4; r < MB; r += 4)
					subblockEdge(y + (size_t)r * (size_t)ys, ys, 1, MB, hev, interior, subLimit);
				subblockEdge(u + (size_t)4 * (size_t)uvs, uvs, 1, MB_UV, hev, interior, subLimit);
				subblockEdge(v + (size_t)4 * (size_t)uvs, uvs, 1, MB_UV, hev, interior, subLimit);
			}
		}
}

/* ---- YCbCr to RGB ---- */

/* the matrix of ITU-R BT.601, studio range, in fixed point of 14 bits */
#define YUV_BITS 14
#define YUV_ROUND (1 << (YUV_BITS - 1))
#define Y_SCALE 19077		/* 1.164383 */
#define V_TO_R 26149		/* 1.596027 */
#define U_TO_G 6419		/* 0.391762 */
#define V_TO_G 13320		/* 0.812968 */
#define U_TO_B 33050		/* 2.017232 */
#define LUMA_BLACK 16
#define CHROMA_ZERO 128

/* a chroma sample at a luma pixel: the four nearest, weighted 9, 3, 3, 1 by nearness (4:2:0, centered) */
static int chromaAt(const unsigned char *plane, int stride, int cw, int ch, int x, int y)
{
	int cx = x >> 1, cy = y >> 1;
	int nx = x & 1 ? cx + 1 : cx - 1, ny = y & 1 ? cy + 1 : cy - 1;

	if (nx < 0)
		nx = 0;
	if (nx >= cw)
		nx = cw - 1;
	if (ny < 0)
		ny = 0;
	if (ny >= ch)
		ny = ch - 1;
	return (9 * plane[(size_t)cy * (size_t)stride + (size_t)cx] + 3 * plane[(size_t)cy * (size_t)stride + (size_t)nx]
		+ 3 * plane[(size_t)ny * (size_t)stride + (size_t)cx] + plane[(size_t)ny * (size_t)stride + (size_t)nx] + 8) >> 4;
}

static void toRGBA(const VP8 *f, uint32_t *out)
{
	int cw = (f->width + 1) / 2, ch = (f->height + 1) / 2;

	for (int y = 0; y < f->height; y++)
		for (int x = 0; x < f->width; x++) {
			int l = Y_SCALE * (f->y[(size_t)y * (size_t)f->yStride + (size_t)x] - LUMA_BLACK);
			int u = chromaAt(f->u, f->uvStride, cw, ch, x, y) - CHROMA_ZERO;
			int v = chromaAt(f->v, f->uvStride, cw, ch, x, y) - CHROMA_ZERO;
			int r = clampPixel((l + V_TO_R * v + YUV_ROUND) >> YUV_BITS);
			int g = clampPixel((l - U_TO_G * u - V_TO_G * v + YUV_ROUND) >> YUV_BITS);
			int b = clampPixel((l + U_TO_B * u + YUV_ROUND) >> YUV_BITS);

			out[(size_t)y * (size_t)f->width + (size_t)x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8
									 | (uint32_t)b;
		}
}

/* a VP8 key frame (RFC 6386, 9.1, 19.1) decoded into ARGB pixels; NULL when it cannot be */
static uint32_t *decodeLossy(const unsigned char *data, size_t size, int *width, int *height)
{
	VP8 f;
	BoolDecoder hdr;
	unsigned long tag;
	size_t firstSize, at;
	uint32_t *out = NULL;

	if (size < VP8_KEY_HEADER)
		return NULL;
	tag = get24(data);
	firstSize = tag >> 5;
	/* a key frame, a version the format has, its start code */
	if ((tag & 1) || ((tag >> 1) & 7) > 3 || data[3] != 0x9d || data[4] != 0x01 || data[5] != 0x2a)
		return NULL;
	memset(&f, 0, sizeof(f));
	f.width = (int)(get16(data + 6) & 0x3fff);
	f.height = (int)(get16(data + 8) & 0x3fff);
	if (f.width == 0 || f.height == 0 || (size_t)f.width * (size_t)f.height > MAX_PIXELS
	    || firstSize > size - VP8_KEY_HEADER)
		return NULL;
	f.mbWide = (f.width + MB - 1) / MB;
	f.mbHigh = (f.height + MB - 1) / MB;
	boolInit(&hdr, data + VP8_KEY_HEADER, firstSize);
	readHeader(&f, &hdr);
	/* the partitions of the tokens: their sizes (3 bytes each but the last), then their data (9.5) */
	at = VP8_KEY_HEADER + firstSize;
	{
		size_t sizes = (size_t)(f.partitions - 1) * 3, start = at + sizes;

		if (sizes > size - at)
			return NULL;
		for (int i = 0; i < f.partitions; i++) {
			size_t length = i < f.partitions - 1 ? get24(data + at + (size_t)i * 3) : size - start;

			if (start > size || length > size - start)
				length = start > size ? 0 : size - start;	/* cut: zeros past the end */
			boolInit(&f.parts[i], data + (start < size ? start : size), length);
			start += length;
		}
	}
	f.yStride = f.mbWide * MB;
	f.uvStride = f.mbWide * MB_UV;
	f.y = malloc((size_t)f.yStride * (size_t)(f.mbHigh * MB));
	f.u = malloc((size_t)f.uvStride * (size_t)(f.mbHigh * MB_UV));
	f.v = malloc((size_t)f.uvStride * (size_t)(f.mbHigh * MB_UV));
	f.mbLevel = malloc((size_t)f.mbWide * (size_t)f.mbHigh);
	f.mbInner = malloc((size_t)f.mbWide * (size_t)f.mbHigh);
	if (f.y && f.u && f.v && f.mbLevel && f.mbInner && decodeMacroblocks(&f, &hdr)) {
		loopFilter(&f);
		out = malloc((size_t)f.width * (size_t)f.height * sizeof(uint32_t));
		if (out)
			toRGBA(&f, out);
	}
	free(f.y);
	free(f.u);
	free(f.v);
	free(f.mbLevel);
	free(f.mbInner);
	*width = f.width;
	*height = f.height;
	return out;
}

/* ------------------------------------------------------------------ */
/* Alpha (RFC 9649, 2.7.1.2)                                          */
/* ------------------------------------------------------------------ */

enum { AlphaRaw, AlphaLossless };
enum { FilterNone, FilterHorizontal, FilterVertical, FilterGradient };

/* the alpha of a lossy frame put into its pixels; 0 when the chunk is broken */
static int applyAlpha(const unsigned char *chunk, size_t size, int width, int height, uint32_t *pixels)
{
	size_t total = (size_t)width * (size_t)height;
	int compression, filter;
	unsigned char *alpha;

	if (size < 1)
		return 0;
	compression = chunk[0] & 3;
	filter = (chunk[0] >> 2) & 3;
	alpha = malloc(total);
	if (alpha == NULL)
		return 0;
	if (compression == AlphaRaw) {
		if (size - 1 < total) {
			free(alpha);
			return 0;
		}
		memcpy(alpha, chunk + 1, total);
	} else if (compression == AlphaLossless) {
		/* an image stream without its header: the frame's size; the alpha in its green */
		uint32_t *argb = decodeLossless(chunk + 1, size - 1, width, height);

		if (argb == NULL) {
			free(alpha);
			return 0;
		}
		for (size_t i = 0; i < total; i++)
			alpha[i] = (unsigned char)(argb[i] >> 8);
		free(argb);
	} else {
		free(alpha);
		return 0;
	}
	/* the filter undone: each value its predictor plus itself, modulo 256 */
	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++) {
			unsigned char *a = &alpha[(size_t)y * (size_t)width + (size_t)x];
			int left = x > 0 ? a[-1] : -1, above = y > 0 ? a[-width] : -1, predictor;

			if (filter == FilterNone || (x == 0 && y == 0))
				predictor = 0;
			else if (y == 0)
				predictor = left;	/* the top row: from the left */
			else if (x == 0)
				predictor = above;	/* the left column: from above */
			else if (filter == FilterHorizontal)
				predictor = left;
			else if (filter == FilterVertical)
				predictor = above;
			else
				predictor = clampByte(left + above - a[-width - 1]);
			*a = (unsigned char)((*a + predictor) & 0xff);
		}
	for (size_t i = 0; i < total; i++)
		pixels[i] = (pixels[i] & 0x00ffffffu) | (uint32_t)alpha[i] << 24;
	free(alpha);
	return 1;
}

/* ------------------------------------------------------------------ */
/* The container (RFC 9649, 2)                                        */
/* ------------------------------------------------------------------ */

typedef struct {
	const unsigned char *vp8, *vp8l, *alph;
	size_t vp8Size, vp8lSize, alphSize;
	int canvasWidth, canvasHeight;	/* VP8X's; 0 none */
	int frameX, frameY;		/* an animation's first frame on the canvas */
} Parts;

static int isChunk(const unsigned char *p, const char *fourcc)
{
	return memcmp(p, fourcc, 4) == 0;
}

/* the chunks of [p, end): the frame's (its first, in an animation) and the canvas */
static void findChunks(const unsigned char *p, const unsigned char *end, Parts *parts, int inFrame)
{
	while (end - p >= CHUNK_HEADER) {
		size_t size = get32(p + 4);
		const unsigned char *payload = p + CHUNK_HEADER;

		if (size > (size_t)(end - payload))
			size = (size_t)(end - payload);	/* cut short: what there is */
		if (isChunk(p, "VP8X") && size >= VP8X_SIZE && !inFrame) {
			parts->canvasWidth = (int)get24(payload + 4) + 1;
			parts->canvasHeight = (int)get24(payload + 7) + 1;
		} else if (isChunk(p, "VP8 ") && !parts->vp8 && !parts->vp8l) {
			parts->vp8 = payload;
			parts->vp8Size = size;
		} else if (isChunk(p, "VP8L") && !parts->vp8 && !parts->vp8l) {
			parts->vp8l = payload;
			parts->vp8lSize = size;
		} else if (isChunk(p, "ALPH") && !parts->alph && !parts->vp8 && !parts->vp8l) {
			parts->alph = payload;
			parts->alphSize = size;
		} else if (isChunk(p, "ANMF") && size >= ANMF_HEADER && !parts->vp8 && !parts->vp8l && !inFrame) {
			/* the first frame: its offset (in pairs of pixels), then its own chunks */
			parts->frameX = (int)get24(payload) * 2;
			parts->frameY = (int)get24(payload + 3) * 2;
			findChunks(payload + ANMF_HEADER, payload + size, parts, 1);
		}
		if (parts->vp8 || parts->vp8l)
			break;
		p = payload + size + (size & 1);	/* chunks padded to an even size */
		if (p > end)
			break;
	}
}

static int findParts(const unsigned char *data, size_t size, Parts *parts)
{
	memset(parts, 0, sizeof(*parts));
	if (size < 12 || !isChunk(data, "RIFF") || !isChunk(data + 8, "WEBP"))
		return 0;
	findChunks(data + 12, data + size, parts, 0);
	return parts->vp8 || parts->vp8l;
}

/* a lossless stream's header (3.4): its signature, size and version; 0 when it is not one */
static int losslessHeader(const unsigned char *p, size_t size, int *width, int *height, int *alpha)
{
	unsigned long bits;

	if (size < VP8L_HEADER || p[0] != VP8L_SIGNATURE)
		return 0;
	bits = get32(p + 1);
	*width = (int)(bits & 0x3fff) + 1;
	*height = (int)((bits >> 14) & 0x3fff) + 1;
	*alpha = (int)((bits >> 28) & 1);
	return (bits >> 29) == 0;	/* version 0 */
}

int R_WebPSize(const unsigned char *data, size_t size, int *width, int *height)
{
	Parts parts;
	int alpha;

	if (!findParts(data, size, &parts))
		return 0;
	if (parts.canvasWidth) {
		*width = parts.canvasWidth;
		*height = parts.canvasHeight;
		return 1;
	}
	if (parts.vp8l)
		return losslessHeader(parts.vp8l, parts.vp8lSize, width, height, &alpha);
	if (parts.vp8Size < VP8_KEY_HEADER)
		return 0;
	*width = (int)(get16(parts.vp8 + 6) & 0x3fff);
	*height = (int)(get16(parts.vp8 + 8) & 0x3fff);
	return *width > 0 && *height > 0;
}

RImage *R_DecodeWebP(const unsigned char *data, size_t size)
{
	Parts parts;
	uint32_t *frame = NULL;
	int width = 0, height = 0, alpha = 0, canvasWidth, canvasHeight;
	RImage *image;

	if (!findParts(data, size, &parts)) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	if (parts.vp8l) {
		if (losslessHeader(parts.vp8l, parts.vp8lSize, &width, &height, &alpha)
		    && (size_t)width * (size_t)height <= MAX_PIXELS)
			frame = decodeLossless(parts.vp8l + VP8L_HEADER, parts.vp8lSize - VP8L_HEADER, width, height);
	} else {
		frame = decodeLossy(parts.vp8, parts.vp8Size, &width, &height);
		if (frame && parts.alph) {
			alpha = 1;
			if (!applyAlpha(parts.alph, parts.alphSize, width, height, frame)) {
				free(frame);
				frame = NULL;
			}
		}
	}
	if (frame == NULL) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	/* on its canvas: the frame at its place, the rest transparent */
	canvasWidth = parts.canvasWidth ? parts.canvasWidth : width;
	canvasHeight = parts.canvasHeight ? parts.canvasHeight : height;
	if ((size_t)canvasWidth * (size_t)canvasHeight > MAX_PIXELS) {
		free(frame);
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	if (canvasWidth != width || canvasHeight != height || parts.frameX || parts.frameY)
		alpha = 1;
	image = RCreateImage((unsigned)canvasWidth, (unsigned)canvasHeight, alpha);
	if (image == NULL) {
		free(frame);
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	if (alpha)
		memset(image->data, 0, (size_t)canvasWidth * (size_t)canvasHeight * 4);
	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++) {
			int cx = x + parts.frameX, cy = y + parts.frameY;
			uint32_t argb = frame[(size_t)y * (size_t)width + (size_t)x];
			unsigned char *p;

			if (cx >= canvasWidth || cy >= canvasHeight)
				continue;
			p = image->data + ((size_t)cy * (size_t)canvasWidth + (size_t)cx) * (alpha ? 4 : 3);
			p[0] = (unsigned char)(argb >> 16);
			p[1] = (unsigned char)(argb >> 8);
			p[2] = (unsigned char)argb;
			if (alpha)
				p[3] = (unsigned char)(argb >> 24);
		}
	free(frame);
	return image;
}
