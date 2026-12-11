/*
 * rasterdevice.c -- the raster device: what a page draws, as pixels (Sextant/SXRaster.h)
 *
 * Every operation comes down to the same step. A shape gives the coverage
 * of each device pixel (rasterizer.c); times the coverage of the clip and
 * the paint's constant alpha, that is how much of the source reaches the
 * pixel; the paint gives the source's colour there (a colour, a gradient,
 * a pattern tile, an image); and the source goes onto the layer being
 * drawn by its blend mode and source-over compositing, the transparency
 * model of PDF (ISO 32000-2, 11.3), which CSS Compositing and Blending
 * Level 1 shares.
 *
 * Layers: the target, white paper, and one transparent layer the
 * target's size for each open group. Closing a group puts its layer onto
 * the one below as a single source, with the group's alpha and blend
 * mode. Its contents were clipped as they were drawn, by every clip open
 * when the group began (clips nest within groups), so the clip is not
 * applied again: an edge pixel would be dimmed twice.
 *
 * Clips: a stack of masks, each the clip below it times the coverage of
 * a path, over the pixels that path reaches.
 *
 * Glyphs are their outlines (SXFontGlyph) filled by the nonzero rule.
 *
 * Strokes are built in the path's user space and taken to the device
 * after, so a matrix that stretches one way gives the pen the shape PDF
 * gives it.
 *
 * An image (SXImage) is decoded by the platform the first time it is
 * drawn, and kept in it (the platform told when it goes, releaseImage):
 * a picture of pixels once, a vector one (SVG) drawn at the size it
 * comes to on the device, again when that changes;
 * an image of pixels is used as it is. A pattern's tile is an image too,
 * filling the unit square of its space.
 *
 * Images placed upright (no rotation or shear, every page that is a
 * picture) are scaled by averaging every source pixel under each target
 * pixel, when that scaled copy is not too large. Others (and those) are
 * a parallelogram filled with the image sampled under the centre of each
 * pixel, bilinearly: only the pixels the clip lets through.
 *
 * Colour arithmetic is in floats from 0 to 1, alpha not premultiplied,
 * as the pixels are kept.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/SXRaster.h>
#include "rasterizerP.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* a matrix term smaller than this does not rotate or shear the image */
#define UPRIGHT_TOLERANCE 1e-9
/* the most pixels an upright image is scaled to whole; one placed larger (most of it outside the page) is sampled */
#define MAX_SCALED_PIXELS (16.0 * 1024 * 1024)
/* the largest image averaged whole and kept for the next drawings at its size */
#define MAX_KEPT_PIXELS (4.0 * 1024 * 1024)
#define PIXEL_CENTRE 0.5
#define CHANNEL_MAX 255.0f
/* how far a flattened curve may stray from the true one, in device pixels */
#define FLATTEN_TOLERANCE 0.15
/* a line width of 0 is the thinnest line the device can draw (ISO 32000-2, 8.4.3.2): one pixel */
#define HAIRLINE_PIXELS 1.0
#define CLIPS_FIRST_CAPACITY 8
#define GROUPS_FIRST_CAPACITY 4
/* a length that comes out a hair over a whole number of pixels through rounding is that number */
#define PIXEL_ROUNDING_TOLERANCE 1e-6
/* the most pixels a raster device draws into: a side and the whole */
#define MAX_RASTER_SIDE (1 << 20)
#define MAX_RASTER_PIXELS (256.0 * 1024 * 1024)

/* ------------------------------------------------------------------ */
/* Pixels                                                             */
/* ------------------------------------------------------------------ */

/* RGBA, 8 bits a channel, not premultiplied, rows top down */
typedef struct {
	unsigned char *rgba;
	int width, height;
} Pixels;

/* width x height transparent pixels; 0 when memory runs out */
static int newPixels(Pixels *pixels, int width, int height)
{
	pixels->width = width;
	pixels->height = height;
	pixels->rgba = calloc((size_t)width * (size_t)height, 4);
	return pixels->rgba != NULL;
}

/* the luminosity weights of the non-separable blend modes (ISO 32000-2, 11.3.5.3) */
#define LUMINOSITY_RED 0.3f
#define LUMINOSITY_GREEN 0.59f
#define LUMINOSITY_BLUE 0.11f
/* the soft light mode's knee, where its curve for the backdrop changes (ISO 32000-2, table 136) */
#define SOFT_LIGHT_KNEE 0.25f

/* ------------------------------------------------------------------ */
/* Blending                                                           */
/* ------------------------------------------------------------------ */

static float multiply(float b, float s)
{
	return b * s;
}

static float screen(float b, float s)
{
	return b + s - b * s;
}

static float hardLight(float b, float s)
{
	return s <= 0.5f ? multiply(b, 2 * s) : screen(b, 2 * s - 1);
}

static float softLight(float b, float s)
{
	float d;

	if (s <= 0.5f)
		return b - (1 - 2 * s) * b * (1 - b);
	d = b <= SOFT_LIGHT_KNEE ? ((16 * b - 12) * b + 4) * b : sqrtf(b);
	return b + (2 * s - 1) * (d - b);
}

/* a separable mode, a channel at a time: b the backdrop's, s the source's */
static float blendChannel(SXBlendMode mode, float b, float s)
{
	switch (mode) {
	case SXBlendMultiply:
		return multiply(b, s);
	case SXBlendScreen:
		return screen(b, s);
	case SXBlendOverlay:
		return hardLight(s, b);
	case SXBlendDarken:
		return fminf(b, s);
	case SXBlendLighten:
		return fmaxf(b, s);
	case SXBlendColorDodge:
		if (b <= 0)
			return 0;
		return s >= 1 ? 1 : fminf(1, b / (1 - s));
	case SXBlendColorBurn:
		if (b >= 1)
			return 1;
		return s <= 0 ? 0 : 1 - fminf(1, (1 - b) / s);
	case SXBlendHardLight:
		return hardLight(b, s);
	case SXBlendSoftLight:
		return softLight(b, s);
	case SXBlendDifference:
		return fabsf(b - s);
	case SXBlendExclusion:
		return b + s - 2 * b * s;
	default:
		return s;
	}
}

static float luminosity(const float c[3])
{
	return LUMINOSITY_RED * c[0] + LUMINOSITY_GREEN * c[1] + LUMINOSITY_BLUE * c[2];
}

/* c brought back within 0 to 1, its luminosity kept */
static void clipColor(float c[3])
{
	float l = luminosity(c), n = fminf(c[0], fminf(c[1], c[2])), x = fmaxf(c[0], fmaxf(c[1], c[2]));

	for (int i = 0; i < 3; i++) {
		if (n < 0 && l - n > 0)
			c[i] = l + (c[i] - l) * l / (l - n);
		if (x > 1 && x - l > 0)
			c[i] = l + (c[i] - l) * (1 - l) / (x - l);
	}
}

static void setLuminosity(float c[3], float l)
{
	float d = l - luminosity(c);

	for (int i = 0; i < 3; i++)
		c[i] += d;
	clipColor(c);
}

static float saturation(const float c[3])
{
	return fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2]));
}

static void setSaturation(float c[3], float s)
{
	int lo = 0, hi = 0, mid;

	for (int i = 1; i < 3; i++) {
		if (c[i] < c[lo])
			lo = i;
		if (c[i] > c[hi])
			hi = i;
	}
	if (lo == hi) {		/* a grey: no hue to keep */
		c[0] = c[1] = c[2] = 0;
		return;
	}
	mid = 3 - lo - hi;
	c[mid] = (c[mid] - c[lo]) * s / (c[hi] - c[lo]);
	c[hi] = s;
	c[lo] = 0;
}

/* the blend of source s onto backdrop b, into out */
static void blend(SXBlendMode mode, const float b[3], const float s[3], float out[3])
{
	int i;

	switch (mode) {
	case SXBlendHue:
		memcpy(out, s, sizeof(float) * 3);
		setSaturation(out, saturation(b));
		setLuminosity(out, luminosity(b));
		break;
	case SXBlendSaturation:
		memcpy(out, b, sizeof(float) * 3);
		setSaturation(out, saturation(s));
		setLuminosity(out, luminosity(b));
		break;
	case SXBlendColor:
		memcpy(out, s, sizeof(float) * 3);
		setLuminosity(out, luminosity(b));
		break;
	case SXBlendLuminosity:
		memcpy(out, b, sizeof(float) * 3);
		setLuminosity(out, luminosity(s));
		break;
	default:
		for (i = 0; i < 3; i++)
			out[i] = blendChannel(mode, b[i], s[i]);
		break;
	}
}

/*
 * The source colour s with alpha sa onto the pixel p (colour and alpha,
 * changed in place): the general compositing formula of ISO 32000-2,
 * 11.3.6, for an isolated, non-knockout group.
 */
static void composite(float p[4], const float s[3], float sa, SXBlendMode mode)
{
	float ba = p[3], oa = sa + ba * (1 - sa), mixed[3];

	if (oa <= 0)
		return;
	if (mode == SXBlendNormal)
		memcpy(mixed, s, sizeof(mixed));
	else
		blend(mode, p, s, mixed);
	for (int i = 0; i < 3; i++) {
		/* where the backdrop is transparent, the source shows unblended */
		float source = (1 - ba) * s[i] + ba * mixed[i];

		p[i] = (sa * source + (1 - sa) * ba * p[i]) / oa;
	}
	p[3] = oa;
}

/* ------------------------------------------------------------------ */
/* The device                                                         */
/* ------------------------------------------------------------------ */

/* an open transparency group: the layer it is drawn into, then what puts it onto the one below */
typedef struct {
	Pixels layer;		/* the target's size, transparent at first */
	int x0, y0, x1, y1;	/* the pixels drawn into it */
	double alpha;
	SXBlendMode blend;
} Group;

typedef struct {
	SXDevice device;
	const SXPlatform *platform;
	Pixels target;
	SX_ClipMask page;	/* the clip of the whole target */
	SX_ClipMask *clips;	/* each one inside the one before it */
	int clipCount, clipCapacity;
	Group *groups;
	int groupCount, groupCapacity;
	/* clips and groups that could not be kept for want of memory: nothing is drawn until they close */
	int lostClips, lostGroups;
	int failed;		/* memory ran out: something was not drawn */
} RasterDevice;

/* ------------------------------------------------------------------ */
/* Images: decoded by the platform, kept in the image                 */
/* ------------------------------------------------------------------ */

/*
 * The largest picture of pixels decoded: one whose header says more
 * pixels is taken as broken (a few bytes may ask for gigabytes); a
 * photograph of a current camera fits
 */
#define MAX_IMAGE_PIXELS (64.0 * 1024 * 1024)
/* the largest drawing of a vector image; larger ones are scaled up */
#define MAX_VECTOR_PIXELS (4.0 * 1024 * 1024)

/* what this device keeps of an image it decoded */
typedef struct {
	Pixels pixels;		/* rgba NULL: not decoded (yet, or it could not be) */
	int scalable;		/* drawn at the size asked for: pixels are of the last size */
	int tried;		/* decoding was tried */
	Pixels scaled;		/* the pixels averaged to the size they were last drawn upright at (rgba NULL: none) */
	/* how pixels goes: the platform's releaseImage (with its data), NULL free */
	void (*release)(void *data, unsigned char *rgba);
	void *releaseData;
} Decoded;

/* the key of what this device decodes into an image */
static const char rasterDecoder;

/* the pixels decoded given back to the platform that decoded them */
static void releasePixels(Decoded *decoded)
{
	if (decoded->pixels.rgba && decoded->release)
		decoded->release(decoded->releaseData, decoded->pixels.rgba);
	else
		free(decoded->pixels.rgba);
	decoded->pixels.rgba = NULL;
}

static void freeDecoded(void *data)
{
	Decoded *decoded = data;

	releasePixels(decoded);
	free(decoded->scaled.rgba);
	free(decoded);
}

/* the pixels of a picture at w x h (a vector one's size; a picture of pixels gives its own) */
static void decode(const RasterDevice *raster, const SXImage *image, Decoded *decoded, int w, int h)
{
	const SXPlatform *platform = raster->platform;
	int width = 0, height = 0, scalable = 0;
	unsigned char *rgba;

	releasePixels(decoded);
	free(decoded->scaled.rgba);
	decoded->scaled = (Pixels){ NULL, 0, 0 };
	decoded->tried = 1;
	if (platform == NULL || platform->decodeImage == NULL)
		return;
	rgba = platform->decodeImage(platform->data, image->bytes, image->size, w, h, MAX_IMAGE_PIXELS, &width, &height,
				     &scalable);
	decoded->pixels = (Pixels){ rgba, width, height };
	decoded->release = platform->releaseImage;
	decoded->releaseData = platform->data;
	decoded->scalable = scalable;
	if (width <= 0 || height <= 0)
		releasePixels(decoded);
}

/*
 * The pixels image is drawn from when it comes to width x height device
 * pixels: a picture's own, a vector one drawn at that size. NULL when it
 * cannot be read. The image keeps them until it is cleared or drawn at
 * another size.
 */
static const Pixels *imagePixels(const RasterDevice *raster, SXImage *image, double width, double height)
{
	Decoded *decoded = image->decoded;
	int w, h;

	if (image->decoder != &rasterDecoder) {
		if (image->decoded && image->freeDecoded)
			image->freeDecoded(image->decoded);
		decoded = calloc(1, sizeof(Decoded));
		image->decoded = decoded;
		image->decoder = decoded ? &rasterDecoder : NULL;
		image->freeDecoded = freeDecoded;
		if (decoded == NULL)
			return NULL;
	}
	if (image->bytes == NULL || !(width > 0 && height > 0))
		return NULL;
	if (width * height > MAX_VECTOR_PIXELS) {
		double s = sqrt(MAX_VECTOR_PIXELS / (width * height));

		width *= s;
		height *= s;
	}
	w = (int)fmax(1, ceil(width));
	h = (int)fmax(1, ceil(height));
	if (!decoded->tried || (decoded->scalable && (decoded->pixels.width != w || decoded->pixels.height != h)))
		decode(raster, image, decoded, w, h);
	return decoded->pixels.rgba ? &decoded->pixels : NULL;
}

/* what an image is drawn from: its own pixels, or those decoded */
static const Pixels *sourcePixels(const RasterDevice *raster, SXImage *image, double width, double height,
				  Pixels *own)
{
	if (image->rgba) {
		*own = (Pixels){ image->rgba, image->width, image->height };
		return image->width > 0 && image->height > 0 ? own : NULL;
	}
	return imagePixels(raster, image, width, height);
}

/* what one target pixel takes of the source along one axis: the source pixels it covers and how much of each */
typedef struct {
	int first, count;	/* the source pixels, from first */
	int weights;		/* where its weights start in the list of all */
} Span;

/*
 * The spans of the target pixels from..from+n of an axis of target size
 * pixels over a source of sourceSize: target pixel t covers [t s, (t + 1) s),
 * s = sourceSize / size, each source pixel weighted by the part of it
 * covered. 0 out of memory.
 */
static int makeSpans(int sourceSize, int size, int from, int n, Span **spans, float **weights)
{
	double s = (double)sourceSize / size;
	size_t total = 0;
	int at = 0;

	*spans = malloc(sizeof(Span) * (size_t)n);
	if (*spans == NULL)
		return 0;
	for (int i = 0; i < n; i++) {
		double start = (from + i) * s, end = start + s;
		int c0 = (int)floor(start), c1 = (int)ceil(end);

		if (c1 > sourceSize)
			c1 = sourceSize;
		if (c0 > c1)
			c0 = c1;
		(*spans)[i] = (Span){ c0, c1 - c0, 0 };
		total += (size_t)(c1 - c0);
	}
	*weights = malloc(sizeof(float) * (total ? total : 1));
	if (*weights == NULL) {
		free(*spans);
		return 0;
	}
	for (int i = 0; i < n; i++) {
		double start = (from + i) * s, end = start + s;
		Span *span = &(*spans)[i];

		span->weights = at;
		for (int c = span->first; c < span->first + span->count; c++)
			(*weights)[at++] = (float)(fmin(end, c + 1) - fmax(start, c));
	}
	return 1;
}

/*
 * The part (x0, y0, w, h) of the image averaged down (or up) to width x
 * height: each target pixel the mean of the source area under it,
 * weighted by how much of each source pixel it covers, colours by their
 * alpha. Only the part is made: what a drawing shows of a large picture.
 * The weight of a source pixel is the product of its weights along each
 * axis: the rows are averaged across first, then the columns down. 0 out
 * of memory.
 */
static int scalePixels(const Pixels *from, int width, int height, int x0, int y0, int w, int h, Pixels *to)
{
	Span *columns = NULL, *rows = NULL;
	float *columnWeights = NULL, *rowWeights = NULL, *across = NULL, *columnArea = NULL, *down = NULL;
	int sourceTop, sourceRows, ok = 0;

	if (!newPixels(to, w, h))
		return 0;
	if (!makeSpans(from->width, width, x0, w, &columns, &columnWeights)
	    || !makeSpans(from->height, height, y0, h, &rows, &rowWeights))
		goto done;
	/* the source rows the part reaches */
	sourceTop = h ? rows[0].first : 0;
	sourceRows = h ? rows[h - 1].first + rows[h - 1].count - sourceTop : 0;
	/* each of them averaged across: per target column, the colours times alpha, and alpha, all times the weights */
	across = malloc(sizeof(float) * 4 * (size_t)w * (size_t)(sourceRows ? sourceRows : 1));
	columnArea = malloc(sizeof(float) * (size_t)(w ? w : 1));
	if (across == NULL || columnArea == NULL)
		goto done;
	for (int x = 0; x < w; x++) {
		float area = 0;

		for (int k = 0; k < columns[x].count; k++)
			area += columnWeights[columns[x].weights + k];
		columnArea[x] = area;
	}
	for (int r = 0; r < sourceRows; r++) {
		const unsigned char *line = from->rgba + (size_t)(sourceTop + r) * (size_t)from->width * 4;
		float *out = across + (size_t)r * (size_t)w * 4;

		for (int x = 0; x < w; x++) {
			const Span *span = &columns[x];
			const float *weight = columnWeights + span->weights;
			const unsigned char *q = line + (size_t)span->first * 4;
			float sum[4] = { 0, 0, 0, 0 };

			for (int k = 0; k < span->count; k++, q += 4) {
				float a = weight[k] * q[3];

				sum[0] += q[0] * a;
				sum[1] += q[1] * a;
				sum[2] += q[2] * a;
				sum[3] += a;
			}
			memcpy(out + (size_t)x * 4, sum, sizeof(sum));
		}
	}
	/* then down, a row of sums at a time: the rows read in their order */
	down = malloc(sizeof(float) * 4 * (size_t)(w ? w : 1));
	if (down == NULL)
		goto done;
	for (int y = 0; y < h; y++) {
		const Span *span = &rows[y];
		const float *weight = rowWeights + span->weights;
		unsigned char *p = to->rgba + (size_t)y * (size_t)w * 4;
		float rowArea = 0;

		memset(down, 0, sizeof(float) * 4 * (size_t)w);
		for (int k = 0; k < span->count; k++) {
			const float *a = across + (size_t)(span->first - sourceTop + k) * (size_t)w * 4;
			float wk = weight[k];

			rowArea += wk;
			for (size_t i = 0; i < (size_t)w * 4; i++)
				down[i] += wk * a[i];
		}
		/* the sums are not negative: + 0.5 rounds them as lround would */
		for (int x = 0; x < w; x++, p += 4) {
			const float *sum = down + (size_t)x * 4;
			float area = rowArea * columnArea[x], toColor = sum[3] > 0 ? 1 / sum[3] : 0;

			for (int c = 0; c < 3; c++)
				p[c] = (unsigned char)(fminf(255, sum[c] * toColor) + 0.5f);
			p[3] = (unsigned char)(area > 0 ? fminf(255, sum[3] / area) + 0.5f : 0);
		}
	}
	ok = 1;
done:
	free(columns);
	free(rows);
	free(columnWeights);
	free(rowWeights);
	free(across);
	free(columnArea);
	free(down);
	if (!ok) {
		free(to->rgba);
		to->rgba = NULL;
	}
	return ok;
}

/* ------------------------------------------------------------------ */
/* Sources                                                            */
/* ------------------------------------------------------------------ */

typedef enum {
	SourceSolid,
	SourceGradient,
	SourceImage,		/* sampled bilinearly, clamped at its edges */
	SourceTile,		/* sampled bilinearly, repeated over the plane */
	SourcePixels,		/* an image already the device's size, read pixel for pixel */
	SourceGradientTile	/* a gradient seen through the unit square of a tile, repeated over the plane */
} SourceKind;

/* what is drawn: the colour at each device pixel */
typedef struct {
	SourceKind kind;
	SXColor color;
	const SXGradient *gradient;
	const Pixels *image;
	SXMatrix deviceToSource;	/* device pixels to the gradient's space, the image's pixels or the tile's square */
	SXMatrix tileToGradient;	/* a gradient tile: its square to the gradient's space */
	int left, top;			/* pixels: the device pixel of the image's top left one */
	float alpha;
	SXBlendMode blend;
} Source;

static void readPixel(const Pixels *image, int x, int y, float out[4])
{
	const unsigned char *p = image->rgba + ((size_t)y * (size_t)image->width + (size_t)x) * 4;

	for (int c = 0; c < 4; c++)
		out[c] = p[c] / CHANNEL_MAX;
}

static void writePixel(Pixels *image, int x, int y, const float in[4])
{
	unsigned char *p = image->rgba + ((size_t)y * (size_t)image->width + (size_t)x) * 4;

	for (int c = 0; c < 4; c++) {
		float v = in[c] < 0 ? 0 : in[c] > 1 ? 1 : in[c];

		p[c] = (unsigned char)(v * CHANNEL_MAX + 0.5f);	/* rounded to the nearest, as lroundf */
	}
}

/* n within 0 to size - 1: clamped, or wrapped round for a tile */
static int within(int n, int size, int wrap)
{
	if (wrap) {
		n %= size;
		return n < 0 ? n + size : n;
	}
	return n < 0 ? 0 : n >= size ? size - 1 : n;
}

/* the image bilinearly sampled at (u, v) in its pixels; colours weighted by their alpha */
static void sample(const Pixels *image, double u, double v, int wrap, float out[4])
{
	double fx = floor(u - PIXEL_CENTRE), fy = floor(v - PIXEL_CENTRE);
	float tx = (float)(u - PIXEL_CENTRE - fx), ty = (float)(v - PIXEL_CENTRE - fy);
	float corner[4], weight[4] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty };
	int x0 = (int)fmax(fmin(fx, INT32_MAX - 1), INT32_MIN), y0 = (int)fmax(fmin(fy, INT32_MAX - 1), INT32_MIN);

	memset(out, 0, sizeof(float) * 4);
	for (int i = 0; i < 4; i++) {
		float w;

		readPixel(image, within(x0 + (i & 1), image->width, wrap), within(y0 + (i >> 1), image->height, wrap),
			  corner);
		w = weight[i] * corner[3];
		for (int c = 0; c < 3; c++)
			out[c] += corner[c] * w;
		out[3] += w;
	}
	for (int c = 0; c < 3; c++)
		out[c] = out[3] > 0 ? out[c] / out[3] : 0;
}

static void colorOf(SXColor c, float out[4])
{
	out[0] = c.r;
	out[1] = c.g;
	out[2] = c.b;
	out[3] = c.a;
}

/* the source's colour and alpha at device pixel (x, y) */
static void sourceAt(const Source *source, int x, int y, float out[4])
{
	double u, v;

	if (source->kind == SourceSolid) {
		colorOf(source->color, out);
		return;
	}
	if (source->kind == SourcePixels) {
		readPixel(source->image, x - source->left, y - source->top, out);
		return;
	}
	SXMatrixApply(source->deviceToSource, x + PIXEL_CENTRE, y + PIXEL_CENTRE, &u, &v);
	if (source->kind == SourceGradientTile)
		SXMatrixApply(source->tileToGradient, u - floor(u), v - floor(v), &u, &v);
	if (source->kind == SourceGradient || source->kind == SourceGradientTile) {
		colorOf(SX_GradientColorAt(source->gradient, u, v), out);
		return;
	}
	sample(source->image, u, v, source->kind == SourceTile, out);
}

/* m, a map to the page, taken on to the device's pixels */
static SXMatrix toDeviceOf(const SXDevice *device, SXMatrix m)
{
	return SXMatrixMultiply(device->pageToDevice, m);
}

/* the source a paint gives; 0 when there is nothing to draw (a gradient or tile flattened to a line) */
static int paintSource(const RasterDevice *raster, const SXPaint *paint, Source *source, Pixels *own)
{
	SXMatrix toDevice = toDeviceOf(&raster->device, paint->paintToPage);

	memset(source, 0, sizeof(*source));
	source->alpha = (float)paint->alpha;
	source->blend = paint->blend;
	switch (paint->kind) {
	case SXPaintSolid:
		source->kind = SourceSolid;
		source->color = paint->color;
		return 1;
	case SXPaintGradient:
		if (paint->gradient == NULL)
			return 0;
		source->kind = SourceGradient;
		source->gradient = paint->gradient;
		return source->gradient->stopCount > 0 && SXMatrixInverse(toDevice, &source->deviceToSource);
	case SXPaintPattern: {
		const Pixels *tile;
		SXMatrix inverse;

		if (paint->tile == NULL && paint->gradient != NULL) {
			/* a gradient seen through the tile's square, each pixel's centre wrapped into it */
			source->kind = SourceGradientTile;
			source->gradient = paint->gradient;
			return source->gradient->stopCount > 0 && SXMatrixInverse(toDevice, &source->deviceToSource)
			    && SXMatrixInverse(paint->gradientToTile, &source->tileToGradient);
		}
		/* the tile fills the unit square of its space: its pixels at the size that square comes to */
		if (paint->tile == NULL || !SXMatrixInverse(toDevice, &inverse))
			return 0;
		tile = sourcePixels(raster, paint->tile, hypot(toDevice.a, toDevice.b), hypot(toDevice.c, toDevice.d),
				    own);
		if (tile == NULL)
			return 0;
		source->kind = SourceTile;
		source->image = tile;
		source->deviceToSource = SXMatrixMultiply((SXMatrix){ tile->width, 0, 0, tile->height, 0, 0 }, inverse);
		return 1;
	}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

static const SX_ClipMask *currentClip(const RasterDevice *raster)
{
	return raster->clipCount ? &raster->clips[raster->clipCount - 1] : &raster->page;
}

/* the layer drawn into: the innermost group's, or the target; NULL while drawing is held back */
static Pixels *currentLayer(RasterDevice *raster)
{
	if (raster->lostClips || raster->lostGroups)
		return NULL;
	return raster->groupCount ? &raster->groups[raster->groupCount - 1].layer : &raster->target;
}

/* the rectangle cut to the clip's; 0 when nothing of it is left */
static int clipRectangle(const RasterDevice *raster, int *x0, int *y0, int *x1, int *y1)
{
	const SX_ClipMask *clip = currentClip(raster);

	*x0 = *x0 > clip->x0 ? *x0 : clip->x0;
	*y0 = *y0 > clip->y0 ? *y0 : clip->y0;
	*x1 = *x1 < clip->x1 ? *x1 : clip->x1;
	*y1 = *y1 < clip->y1 ? *y1 : clip->y1;
	return *x0 < *x1 && *y0 < *y1;
}

/* the pixels drawn into the innermost group grow to take in the rectangle */
static void markDrawn(RasterDevice *raster, int x0, int y0, int x1, int y1)
{
	Group *group;

	if (raster->groupCount == 0)
		return;
	group = &raster->groups[raster->groupCount - 1];
	if (group->x0 >= group->x1) {
		group->x0 = x0;
		group->y0 = y0;
		group->x1 = x1;
		group->y1 = y1;
		return;
	}
	group->x0 = x0 < group->x0 ? x0 : group->x0;
	group->y0 = y0 < group->y0 ? y0 : group->y0;
	group->x1 = x1 > group->x1 ? x1 : group->x1;
	group->y1 = y1 > group->y1 ? y1 : group->y1;
}

/*
 * The source onto the current layer over the rectangle [x0, x1) x [y0, y1)
 * of device pixels, which lies within the clip's: through coverage, a
 * row after row array of the rectangle's pixels (NULL: all of each), and
 * through the clip's mask when clipped.
 */
static void paintArea(RasterDevice *raster, int x0, int y0, int x1, int y1, const float *coverage, int clipped,
		      const Source *source)
{
	Pixels *layer = currentLayer(raster);
	const SX_ClipMask *clip = currentClip(raster);
	int width = x1 - x0, solid = source->kind == SourceSolid, opaque = 0;
	double *columns = NULL;
	float color[4];
	unsigned char bytes[4];

	if (layer == NULL || x0 >= x1 || y0 >= y1)
		return;
	markDrawn(raster, x0, y0, x1, y1);
	if (solid) {
		colorOf(source->color, color);
		/* an opaque color painted normally: the bytes a pixel it wholly covers gets, worked out once */
		opaque = source->blend == SXBlendNormal && color[3] * source->alpha >= 1;
		if (opaque) {
			Pixels one = { bytes, 1, 1 };
			float s[4] = { color[0], color[1], color[2], 1 };

			writePixel(&one, 0, 0, s);
		}
	}
	if (opaque && coverage == NULL && !clipped) {
		/* every pixel wholly covered: the first row made, the others copies of it */
		unsigned char *first = layer->rgba + ((size_t)y0 * (size_t)layer->width + (size_t)x0) * 4;

		for (int x = 0; x < width; x++)
			memcpy(first + (size_t)x * 4, bytes, 4);
		for (int y = y0 + 1; y < y1; y++)
			memcpy(layer->rgba + ((size_t)y * (size_t)layer->width + (size_t)x0) * 4, first, (size_t)width * 4);
		return;
	}
	/* a clip without a mask is a rectangle: how much of each column and of each row it lets through, the pixel
	 * the product (as SX_ClipMaskAt gives it), the columns' worked out once */
	if (clipped && clip->coverage == NULL) {
		columns = malloc(sizeof(double) * (size_t)width);
		for (int x = x0; columns && x < x1; x++) {
			double w = fmin(x + 1, clip->right) - fmax(x, clip->left);

			columns[x - x0] = x < clip->x0 || x >= clip->x1 || w < 0 ? 0 : w;
		}
	}
	for (int y = y0; y < y1; y++) {
		double row = 0;

		if (columns) {
			row = fmin(y + 1, clip->bottom) - fmax(y, clip->top);
			if (y < clip->y0 || y >= clip->y1 || row < 0)
				continue;
		}
		for (int x = x0; x < x1; x++) {
			float amount = coverage ? fminf(coverage[(size_t)(y - y0) * (size_t)width + (size_t)(x - x0)], 1) : 1;
			float s[4], p[4];

			if (columns)
				amount *= columns[x - x0] * row <= 0 ? 0.0f : (float)(columns[x - x0] * row);
			else if (clipped)
				amount *= SX_ClipMaskAt(clip, x, y);
			if (amount <= 0)
				continue;
			if (opaque && amount >= 1) {
				memcpy(layer->rgba + ((size_t)y * (size_t)layer->width + (size_t)x) * 4, bytes, 4);
				continue;
			}
			if (solid)
				memcpy(s, color, sizeof(s));
			else
				sourceAt(source, x, y, s);
			amount *= s[3] * source->alpha;
			if (amount <= 0)
				continue;
			if (amount >= 1 && source->blend == SXBlendNormal) {
				/* opaque and normal: the source replaces the pixel (what composite gives then) */
				s[3] = 1;
				writePixel(layer, x, y, s);
				continue;
			}
			readPixel(layer, x, y, p);
			composite(p, s, amount, source->blend);
			writePixel(layer, x, y, p);
		}
	}
	free(columns);
}

/* the device pixels a flattened path covers within the clip, as coverage: NULL when there are none, or when
 * memory ran out (then *ranOut is set) */
static float *clippedCoverage(const RasterDevice *raster, const SX_FlatPath *flat, SXFillRule rule, int *x0,
			      int *y0, int *x1, int *y1, int *ranOut)
{
	int rowMin, rowMax;
	float *coverage;

	*ranOut = flat->failed;
	if (flat->failed || !SX_FlatPathPixelBounds(flat, x0, y0, x1, y1) || !clipRectangle(raster, x0, y0, x1, y1))
		return NULL;
	coverage = SX_FlatPathCoverageIn(flat, *x0, *y0, *x1 - *x0, *y1 - *y0, rule, &rowMin, &rowMax);
	*ranOut = coverage == NULL;
	return coverage;
}

static void fillFlat(RasterDevice *raster, const SX_FlatPath *flat, SXFillRule rule, const Source *source)
{
	int x0, y0, x1, y1, ranOut;
	float *coverage;

	if (currentLayer(raster) == NULL)
		return;
	coverage = clippedCoverage(raster, flat, rule, &x0, &y0, &x1, &y1, &ranOut);
	if (ranOut)
		raster->failed = 1;
	if (coverage == NULL)
		return;
	paintArea(raster, x0, y0, x1, y1, coverage, 1, source);
	free(coverage);
}

/* ------------------------------------------------------------------ */
/* Operations                                                         */
/* ------------------------------------------------------------------ */

static void rasterFillPath(SXDevice *device, const SXPath *path, SXMatrix ctm, SXFillRule rule,
			   const SXPaint *paint)
{
	RasterDevice *raster = (RasterDevice *)device;
	SX_FlatPath flat;
	Source source;
	Pixels own;

	if (currentLayer(raster) == NULL || !paintSource(raster, paint, &source, &own))
		return;
	SX_FlattenPath(path, toDeviceOf(device, ctm), FLATTEN_TOLERANCE, &flat);
	fillFlat(raster, &flat, rule, &source);
	SX_FreeFlatPath(&flat);
}

static void rasterStrokePath(SXDevice *device, const SXPath *path, SXMatrix ctm, const SXStrokeStyle *style,
			     const SXPaint *paint)
{
	RasterDevice *raster = (RasterDevice *)device;
	SXMatrix toDevice = toDeviceOf(device, ctm);
	double stretch = SX_MatrixMaxStretch(toDevice), scale = SX_MatrixScale(toDevice);
	SX_Pen pen = { style->width, style->cap, style->join, style->miterLimit, style->dash, style->dashCount,
		       style->dashOffset, stretch };
	SX_FlatPath line, outline;
	Source source;
	Pixels own;

	if (currentLayer(raster) == NULL || !(scale > 0) || !paintSource(raster, paint, &source, &own))
		return;
	if (pen.width <= 0)
		pen.width = HAIRLINE_PIXELS / scale;
	/* built in user space, within the tolerance once the most stretched way is taken to the device */
	SX_FlattenPath(path, SXIdentityMatrix, FLATTEN_TOLERANCE / stretch, &line);
	SX_InitFlatPath(&outline);
	SX_StrokeFlatPath(&line, &pen, &outline);
	SX_TransformFlatPath(&outline, toDevice);
	fillFlat(raster, &outline, SXFillNonZero, &source);
	SX_FreeFlatPath(&line);
	SX_FreeFlatPath(&outline);
}

static int isUpright(SXMatrix m)
{
	return fabs(m.b) < UPRIGHT_TOLERANCE && fabs(m.c) < UPRIGHT_TOLERANCE && m.a > 0 && m.d > 0;
}

/*
 * An image placed upright: averaged down (or up) to the pixels it covers,
 * its corners on whole pixels. kept (NULL: none, the image's own pixels)
 * keeps the whole image at that size for the next drawing at it, the
 * part shown made alone otherwise.
 */
static void drawUpright(RasterDevice *raster, const Pixels *image, SXMatrix m, Source *source, Pixels *kept)
{
	double left = fmax(fmin(round(m.e), INT32_MAX), INT32_MIN), top = fmax(fmin(round(m.f), INT32_MAX), INT32_MIN);
	double right = fmax(fmin(round(m.e + m.a), INT32_MAX), INT32_MIN);
	double bottom = fmax(fmin(round(m.f + m.d), INT32_MAX), INT32_MIN);
	int x0 = (int)left, y0 = (int)top, x1 = (int)right, y1 = (int)bottom;
	Pixels scaled = { NULL, 0, 0 };

	if (x1 <= x0 || y1 <= y0)
		return;
	source->kind = SourcePixels;
	source->left = x0;
	source->top = y0;
	if (!clipRectangle(raster, &x0, &y0, &x1, &y1))
		return;
	if (right - left == image->width && bottom - top == image->height) {
		source->image = image;
	} else if (kept && kept->rgba && kept->width == (int)(right - left) && kept->height == (int)(bottom - top)) {
		source->image = kept;
	} else if (kept && (right - left) * (bottom - top) <= MAX_KEPT_PIXELS
		   && scalePixels(image, (int)(right - left), (int)(bottom - top), 0, 0, (int)(right - left),
				  (int)(bottom - top), &scaled)) {
		free(kept->rgba);
		*kept = scaled;
		scaled.rgba = NULL;
		source->image = kept;
	} else if (scalePixels(image, (int)(right - left), (int)(bottom - top), x0 - source->left, y0 - source->top,
			       x1 - x0, y1 - y0, &scaled)) {
		/* only the part the clip lets through, its top left pixel the clip's */
		source->image = &scaled;
		source->left = x0;
		source->top = y0;
	} else {
		raster->failed = 1;
		return;
	}
	paintArea(raster, x0, y0, x1, y1, NULL, 1, source);
	free(scaled.rgba);
}

/* whether the unit square toDevice places reaches what the clip lets through (its bounding box does) */
static int placedInClip(const RasterDevice *raster, SXMatrix toDevice)
{
	double xs[4] = { toDevice.e, toDevice.e + toDevice.a, toDevice.e + toDevice.c, toDevice.e + toDevice.a + toDevice.c };
	double ys[4] = { toDevice.f, toDevice.f + toDevice.b, toDevice.f + toDevice.d, toDevice.f + toDevice.b + toDevice.d };
	double minX = xs[0], maxX = xs[0], minY = ys[0], maxY = ys[0];
	int x0, y0, x1, y1;

	for (int i = 1; i < 4; i++) {
		minX = fmin(minX, xs[i]);
		maxX = fmax(maxX, xs[i]);
		minY = fmin(minY, ys[i]);
		maxY = fmax(maxY, ys[i]);
	}
	if (isnan(minX) || isnan(maxX) || isnan(minY) || isnan(maxY))
		return 0;
	x0 = (int)fmax(fmin(floor(minX), INT32_MAX), INT32_MIN);
	y0 = (int)fmax(fmin(floor(minY), INT32_MAX), INT32_MIN);
	x1 = (int)fmax(fmin(ceil(maxX), INT32_MAX), INT32_MIN);
	y1 = (int)fmax(fmin(ceil(maxY), INT32_MAX), INT32_MIN);
	return clipRectangle(raster, &x0, &y0, &x1, &y1);
}

static void rasterDrawImage(SXDevice *device, SXImage *drawn, SXMatrix placement, double alpha, SXBlendMode mode)
{
	RasterDevice *raster = (RasterDevice *)device;
	SXMatrix toDevice = toDeviceOf(device, placement), inverse;
	Source source = { .alpha = (float)alpha, .blend = mode };
	const Pixels *image;
	Pixels own;

	if (currentLayer(raster) == NULL || drawn == NULL)
		return;
	if (!placedInClip(raster, toDevice))
		return;		/* nothing to draw: nothing to decode */
	image = sourcePixels(raster, drawn, hypot(toDevice.a, toDevice.b), hypot(toDevice.c, toDevice.d), &own);
	if (image == NULL)
		return;
	source.image = image;
	if (isUpright(toDevice) && fabs(toDevice.a * toDevice.d) <= MAX_SCALED_PIXELS) {
		Decoded *decoded = drawn->rgba == NULL && drawn->decoder == &rasterDecoder ? drawn->decoded : NULL;

		drawUpright(raster, image, toDevice, &source, decoded ? &decoded->scaled : NULL);
	} else if (SXMatrixInverse(toDevice, &inverse)) {
		SXPath square;
		SX_FlatPath flat;
		SXMatrix toPixels = { image->width, 0, 0, image->height, 0, 0 };

		source.kind = SourceImage;
		source.deviceToSource = SXMatrixMultiply(toPixels, inverse);
		SXInitPath(&square);
		SXPathRectangle(&square, 0, 0, 1, 1);
		SX_FlattenPath(&square, toDevice, FLATTEN_TOLERANCE, &flat);
		fillFlat(raster, &flat, SXFillNonZero, &source);
		SX_FreeFlatPath(&flat);
		SXFreePath(&square);
	}
}

static void rasterPushClip(SXDevice *device, const SXPath *path, SXMatrix ctm, SXFillRule rule)
{
	RasterDevice *raster = (RasterDevice *)device;
	const SX_ClipMask *outer = currentClip(raster);
	SX_ClipMask clip = { 0, 0, 0, 0, NULL, 0, 0, 0, 0 };
	double left, top, right, bottom;
	SX_FlatPath flat;
	int x0, y0, x1, y1, ranOut = 0;

	if (raster->lostClips || raster->lostGroups) {
		raster->lostClips++;
		return;
	}
	if (raster->clipCount == raster->clipCapacity) {
		int capacity = raster->clipCapacity ? raster->clipCapacity * 2 : CLIPS_FIRST_CAPACITY;
		SX_ClipMask *grown = realloc(raster->clips, sizeof(SX_ClipMask) * (size_t)capacity);

		if (grown == NULL) {
			raster->failed = 1;
			raster->lostClips++;
			return;
		}
		raster->clips = grown;
		raster->clipCapacity = capacity;
		outer = currentClip(raster);
	}
	SX_FlattenPath(path, toDeviceOf(device, ctm), FLATTEN_TOLERANCE, &flat);
	if (flat.failed) {
		ranOut = 1;
	} else if (SX_FlatPathRectangle(&flat, &left, &top, &right, &bottom)) {
		/* an axis-aligned rectangle (a box's overflow clip): no mask of its own, its edges kept as they are (a
		 * pixel they cross passes in part); a mask only when the outer clip has one, the two multiplied */
		x0 = (int)floor(left), y0 = (int)floor(top), x1 = (int)ceil(right), y1 = (int)ceil(bottom);
		if (clipRectangle(raster, &x0, &y0, &x1, &y1)) {
			SX_ClipMask rectangle = { x0, y0, x1, y1, NULL, left, top, right, bottom };

			if (outer->coverage == NULL) {
				clip = rectangle;
				clip.left = fmax(left, outer->left);
				clip.top = fmax(top, outer->top);
				clip.right = fmin(right, outer->right);
				clip.bottom = fmin(bottom, outer->bottom);
			} else if (!SX_InitClipMask(&clip, x0, y0, x1, y1)) {
				ranOut = 1;
			} else {
				for (int y = y0; y < y1; y++)
					for (int x = x0; x < x1; x++)
						clip.coverage[(size_t)(y - y0) * (size_t)(x1 - x0) + (size_t)(x - x0)]
						    = (unsigned char)(SX_ClipMaskAt(outer, x, y) * SX_ClipMaskAt(&rectangle, x, y)
								      * SX_CLIP_OPAQUE + 0.5f);
			}
		}
	} else if (SX_FlatPathPixelBounds(&flat, &x0, &y0, &x1, &y1) && clipRectangle(raster, &x0, &y0, &x1, &y1)) {
		/* the path's coverage over the pixels both it and the outer clip reach, times the outer clip */
		if (!SX_InitClipMask(&clip, x0, y0, x1, y1) || !SX_ClipMaskAddPath(&clip, &flat, rule))
			ranOut = 1;
		else
			SX_ClipMaskIntersect(&clip, outer);
	}
	/* else the path covers nothing the outer clip lets through: an empty rectangle, nothing passes */
	SX_FreeFlatPath(&flat);
	if (ranOut) {
		/* a clip that cannot be kept: nothing is drawn until it closes */
		SX_FreeClipMask(&clip);
		raster->failed = 1;
		raster->lostClips++;
		return;
	}
	raster->clips[raster->clipCount++] = clip;
}

static void rasterPopClip(SXDevice *device)
{
	RasterDevice *raster = (RasterDevice *)device;

	if (raster->lostClips) {
		raster->lostClips--;
		return;
	}
	if (raster->clipCount == 0)
		return;
	SX_FreeClipMask(&raster->clips[--raster->clipCount]);
}

static void rasterBeginGroup(SXDevice *device, double alpha, SXBlendMode mode)
{
	RasterDevice *raster = (RasterDevice *)device;
	Group group = { { NULL, 0, 0 }, 0, 0, 0, 0, alpha, mode };

	if (raster->lostClips || raster->lostGroups) {
		raster->lostGroups++;
		return;
	}
	if (raster->groupCount == raster->groupCapacity) {
		int capacity = raster->groupCapacity ? raster->groupCapacity * 2 : GROUPS_FIRST_CAPACITY;
		Group *grown = realloc(raster->groups, sizeof(Group) * (size_t)capacity);

		if (grown == NULL) {
			raster->failed = 1;
			raster->lostGroups++;
			return;
		}
		raster->groups = grown;
		raster->groupCapacity = capacity;
	}
	if (!newPixels(&group.layer, raster->target.width, raster->target.height)) {
		raster->failed = 1;
		raster->lostGroups++;
		return;
	}
	raster->groups[raster->groupCount++] = group;
}

static void rasterEndGroup(SXDevice *device)
{
	RasterDevice *raster = (RasterDevice *)device;
	Group group;
	Source source;

	if (raster->lostGroups) {
		raster->lostGroups--;
		return;
	}
	if (raster->groupCount == 0)
		return;
	group = raster->groups[--raster->groupCount];
	memset(&source, 0, sizeof(source));
	source.kind = SourcePixels;
	source.image = &group.layer;
	source.alpha = (float)group.alpha;
	source.blend = group.blend;
	/* its contents were clipped as they were drawn */
	paintArea(raster, group.x0, group.y0, group.x1, group.y1, NULL, 0, &source);
	free(group.layer.rgba);
}

/*
 * Filters on a group (Filter Effects 1, 12 and 15): a color matrix on
 * its pixels as they are; a Gaussian blur, as three box blurs (15:
 * the box width from the standard deviation), on premultiplied colors;
 * a shadow, the shape's alpha in its color, blurred and moved, under it.
 * Blurs and shadows reach past what was drawn: the group grows to hold
 * them, within the target.
 */

#define BLUR_REACH 3			/* a blur reaches three standard deviations out */

static float clamp01(double v)
{
	return v < 0 ? 0.0f : v > 1 ? 1.0f : (float)v;
}

static unsigned char byteOf(float v)
{
	return (unsigned char)(clamp01(v) * 255.0f + 0.5f);
}

static void colorMatrix(Pixels *layer, int x0, int y0, int x1, int y1, const double m[20])
{
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			unsigned char *p = layer->rgba + ((size_t)y * (size_t)layer->width + (size_t)x) * 4;
			double in[4] = { p[0] / 255.0, p[1] / 255.0, p[2] / 255.0, p[3] / 255.0 };

			for (int row = 0; row < 4; row++) {
				const double *r = m + row * 5;

				p[row] = byteOf((float)(r[0] * in[0] + r[1] * in[1] + r[2] * in[2] + r[3] * in[3] + r[4]));
			}
		}
}

/* one pass of a box blur 2 half + 1 wide along rows (dx 1) or columns, of a premultiplied w x h buffer */
static void boxPass(float *buf, float *line, int w, int h, int half, int alongRows)
{
	int n = alongRows ? w : h, lines = alongRows ? h : w;
	float scale = 1.0f / (float)(2 * half + 1);

	for (int l = 0; l < lines; l++) {
		float sum[4] = { 0, 0, 0, 0 };

		for (int i = 0; i < n; i++)
			memcpy(line + i * 4, buf + (alongRows ? ((size_t)l * w + i) : ((size_t)i * w + l)) * 4,
			       4 * sizeof(float));
		for (int i = -half; i <= half; i++)
			if (i >= 0 && i < n)
				for (int c = 0; c < 4; c++)
					sum[c] += line[i * 4 + c];
		for (int i = 0; i < n; i++) {
			float *out = buf + (alongRows ? ((size_t)l * w + i) : ((size_t)i * w + l)) * 4;
			int add = i + half + 1, drop = i - half;

			for (int c = 0; c < 4; c++)
				out[c] = sum[c] * scale;
			for (int c = 0; c < 4; c++) {
				if (add < n)
					sum[c] += line[add * 4 + c];
				if (drop >= 0)
					sum[c] -= line[drop * 4 + c];
			}
		}
	}
}

/* a Gaussian blur of standard deviation sigma device pixels, of a premultiplied w x h buffer; 0 when memory ran out */
static int gaussian(float *buf, int w, int h, double sigma)
{
	/* the box width that three passes make into the Gaussian (Filter Effects 1, 15.13) */
	int d = (int)floor(sigma * 3 * sqrt(2 * M_PI) / 4 + 0.5), half = d / 2;
	float *line;

	if (half < 1)
		return 1;
	line = malloc(sizeof(float) * 4 * (size_t)(w > h ? w : h));
	if (line == NULL)
		return 0;
	for (int pass = 0; pass < 3; pass++) {
		boxPass(buf, line, w, h, half, 1);
		boxPass(buf, line, w, h, half, 0);
	}
	free(line);
	return 1;
}

/* the group's pixels of x0, y0 to x1, y1 as premultiplied floats (malloc'ed), moved by dx, dy; NULL out of memory */
static float *premultiplied(const Pixels *layer, int x0, int y0, int x1, int y1, int dx, int dy)
{
	int w = x1 - x0, h = y1 - y0;
	float *buf = calloc((size_t)w * (size_t)h * 4, sizeof(float));

	if (buf == NULL)
		return NULL;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int sx = x0 + x - dx, sy = y0 + y - dy;
			const unsigned char *p;
			float a, *o = buf + ((size_t)y * w + x) * 4;

			if (sx < 0 || sy < 0 || sx >= layer->width || sy >= layer->height)
				continue;
			p = layer->rgba + ((size_t)sy * (size_t)layer->width + (size_t)sx) * 4;
			a = p[3] / 255.0f;
			o[0] = p[0] / 255.0f * a, o[1] = p[1] / 255.0f * a, o[2] = p[2] / 255.0f * a, o[3] = a;
		}
	return buf;
}

static void putPremultiplied(Pixels *layer, int x0, int y0, int x1, int y1, const float *buf)
{
	int w = x1 - x0;

	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			const float *i = buf + ((size_t)(y - y0) * w + (x - x0)) * 4;
			unsigned char *p = layer->rgba + ((size_t)y * (size_t)layer->width + (size_t)x) * 4;
			float a = i[3];

			p[3] = byteOf(a);
			for (int c = 0; c < 3; c++)
				p[c] = a > 0 ? byteOf(i[c] / a) : 0;
		}
}

static void rasterFilterGroup(SXDevice *device, const SXFilter *steps, int count, SXMatrix ctm)
{
	RasterDevice *raster = (RasterDevice *)device;
	SXMatrix m = SXMatrixMultiply(device->pageToDevice, ctm);
	double scale = sqrt(fabs(m.a * m.d - m.b * m.c));
	Group *g;

	if (raster->lostGroups || raster->groupCount == 0)
		return;
	g = &raster->groups[raster->groupCount - 1];
	for (int s = 0; s < count && g->x0 < g->x1; s++) {
		const SXFilter *f = &steps[s];
		double sigma = f->radius * scale;
		int dx = 0, dy = 0, reach = (int)ceil(BLUR_REACH * sigma), x0, y0, x1, y1;
		float *buf, *shadow;

		if (f->kind == SXFilterColorMatrix) {
			colorMatrix(&g->layer, g->x0, g->y0, g->x1, g->y1, f->matrix);
			continue;
		}
		if (f->kind == SXFilterShadow) {
			dx = (int)lround(m.a * f->dx + m.c * f->dy);
			dy = (int)lround(m.b * f->dx + m.d * f->dy);
		}
		/* what it reaches, within the target */
		x0 = g->x0 + (dx < 0 ? dx : 0) - reach, y0 = g->y0 + (dy < 0 ? dy : 0) - reach;
		x1 = g->x1 + (dx > 0 ? dx : 0) + reach, y1 = g->y1 + (dy > 0 ? dy : 0) + reach;
		x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
		x1 = x1 > g->layer.width ? g->layer.width : x1, y1 = y1 > g->layer.height ? g->layer.height : y1;
		if (x0 >= x1 || y0 >= y1)
			continue;
		buf = premultiplied(&g->layer, x0, y0, x1, y1, 0, 0);
		if (buf == NULL) {
			raster->failed = 1;
			return;
		}
		if (f->kind == SXFilterBlur) {
			if (!gaussian(buf, x1 - x0, y1 - y0, sigma))
				raster->failed = 1;
		} else {
			shadow = premultiplied(&g->layer, x0, y0, x1, y1, dx, dy);
			if (shadow == NULL) {
				free(buf);
				raster->failed = 1;
				return;
			}
			/* the shape in the shadow's color */
			for (size_t i = 0; i < (size_t)(x1 - x0) * (size_t)(y1 - y0); i++) {
				float a = shadow[i * 4 + 3] * f->color.a;

				shadow[i * 4] = f->color.r * a, shadow[i * 4 + 1] = f->color.g * a;
				shadow[i * 4 + 2] = f->color.b * a, shadow[i * 4 + 3] = a;
			}
			if (!gaussian(shadow, x1 - x0, y1 - y0, sigma))
				raster->failed = 1;
			/* the group over its shadow */
			for (size_t i = 0; i < (size_t)(x1 - x0) * (size_t)(y1 - y0); i++) {
				float under = 1 - buf[i * 4 + 3];

				for (int c = 0; c < 4; c++)
					buf[i * 4 + c] += shadow[i * 4 + c] * under;
			}
			free(shadow);
		}
		putPremultiplied(&g->layer, x0, y0, x1, y1, buf);
		free(buf);
		g->x0 = x0, g->y0 = y0, g->x1 = x1, g->y1 = y1;
	}
}

static void rasterFillGlyph(SXDevice *device, SXFont *font, unsigned glyph, SXMatrix glyphToPage,
			    const SXPaint *paint, const char *text)
{
	double advance;
	const SXPath *outline = SXFontGlyph(font, glyph, &advance);

	(void)text;		/* pixels keep no text */
	if (outline)
		rasterFillPath(device, outline, glyphToPage, SXFillNonZero, paint);
}

/* pixels keep no links */
static const SXDeviceOps rasterOps = {
	.fillPath = rasterFillPath,
	.strokePath = rasterStrokePath,
	.drawImage = rasterDrawImage,
	.pushClip = rasterPushClip,
	.popClip = rasterPopClip,
	.beginGroup = rasterBeginGroup,
	.endGroup = rasterEndGroup,
	.filterGroup = rasterFilterGroup,
	.fillGlyph = rasterFillGlyph,
};

static int drawableSize(int width, int height)
{
	return width > 0 && height > 0 && width <= MAX_RASTER_SIDE && height <= MAX_RASTER_SIDE
	    && (double)width * height <= MAX_RASTER_PIXELS;
}

SXDevice *SXNewRasterDevice(unsigned char *rgba, int width, int height, double pixelsPerPoint,
			    const SXPlatform *platform)
{
	RasterDevice *raster;

	if (rgba == NULL || !drawableSize(width, height) || !(pixelsPerPoint > 0))
		return NULL;
	raster = calloc(1, sizeof(RasterDevice));
	if (raster == NULL)
		return NULL;
	raster->device.ops = &rasterOps;
	raster->device.pageToDevice = (SXMatrix){ pixelsPerPoint, 0, 0, pixelsPerPoint, 0, 0 };
	raster->platform = platform;
	raster->target = (Pixels){ rgba, width, height };
	raster->page.x1 = width;
	raster->page.y1 = height;
	raster->page.right = width;
	raster->page.bottom = height;
	/* white paper */
	memset(rgba, 0xff, (size_t)width * (size_t)height * 4);
	return &raster->device;
}

int SXFinishRasterDevice(SXDevice *device)
{
	RasterDevice *raster = (RasterDevice *)device;
	int drawn;

	if (raster == NULL)
		return 0;
	/* what a page left open: its groups go onto the page as they would have */
	raster->lostClips = 0;
	while (raster->lostGroups || raster->groupCount)
		rasterEndGroup(&raster->device);
	while (raster->clipCount)
		rasterPopClip(&raster->device);
	drawn = !raster->failed;
	free(raster->clips);
	free(raster->groups);
	free(raster);
	return drawn;
}

int SXRasterSize(double width, double height, double pixelsPerPoint, int *pixelWidth, int *pixelHeight)
{
	double w, h;

	if (!(width > 0) || !(height > 0) || !(pixelsPerPoint > 0))
		return 0;
	w = fmax(1, ceil(width * pixelsPerPoint - PIXEL_ROUNDING_TOLERANCE));
	h = fmax(1, ceil(height * pixelsPerPoint - PIXEL_ROUNDING_TOLERANCE));
	if (w > MAX_RASTER_SIDE || h > MAX_RASTER_SIDE || !drawableSize((int)w, (int)h))
		return 0;
	*pixelWidth = (int)w;
	*pixelHeight = (int)h;
	return 1;
}
