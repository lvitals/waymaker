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
 * drawn, and kept in it: a picture of pixels once, a vector one (SVG)
 * drawn at the size it comes to on the device, again when that changes;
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

/* a matrix term smaller than this does not rotate or shear the image */
#define UPRIGHT_TOLERANCE 1e-9
/* the most pixels an upright image is scaled to whole; one placed larger (most of it outside the page) is sampled */
#define MAX_SCALED_PIXELS (16.0 * 1024 * 1024)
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
} Decoded;

/* the key of what this device decodes into an image */
static const char rasterDecoder;

static void freeDecoded(void *data)
{
	Decoded *decoded = data;

	free(decoded->pixels.rgba);
	free(decoded);
}

/* the pixels of a picture at w x h (a vector one's size; a picture of pixels gives its own) */
static void decode(const RasterDevice *raster, const SXImage *image, Decoded *decoded, int w, int h)
{
	const SXPlatform *platform = raster->platform;
	int width = 0, height = 0, scalable = 0;
	unsigned char *rgba;

	free(decoded->pixels.rgba);
	decoded->pixels.rgba = NULL;
	decoded->tried = 1;
	if (platform == NULL || platform->decodeImage == NULL)
		return;
	rgba = platform->decodeImage(platform->data, image->bytes, image->size, w, h, MAX_IMAGE_PIXELS, &width, &height,
				     &scalable);
	if (rgba && (width <= 0 || height <= 0)) {
		free(rgba);
		rgba = NULL;
	}
	decoded->pixels = (Pixels){ rgba, width, height };
	decoded->scalable = scalable;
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

/*
 * The image averaged down (or up) to width x height: each target pixel
 * the mean of the source area under it, weighted by how much of each
 * source pixel it covers, colours by their alpha. 0 out of memory.
 */
static int scalePixels(const Pixels *from, int width, int height, Pixels *to)
{
	double sx = (double)from->width / width, sy = (double)from->height / height;

	if (!newPixels(to, width, height))
		return 0;
	for (int y = 0; y < height; y++) {
		double top = y * sy, bottom = top + sy;
		int r0 = (int)floor(top), r1 = (int)ceil(bottom);

		if (r1 > from->height)
			r1 = from->height;
		for (int x = 0; x < width; x++) {
			double left = x * sx, right = left + sx, sum[4] = { 0, 0, 0, 0 }, area = 0;
			int c0 = (int)floor(left), c1 = (int)ceil(right);
			unsigned char *p = to->rgba + ((size_t)y * (size_t)width + (size_t)x) * 4;

			if (c1 > from->width)
				c1 = from->width;
			for (int r = r0; r < r1; r++) {
				double wy = fmin(bottom, r + 1) - fmax(top, r);

				for (int c = c0; c < c1; c++) {
					const unsigned char *q = from->rgba + ((size_t)r * (size_t)from->width + (size_t)c) * 4;
					double w = wy * (fmin(right, c + 1) - fmax(left, c)), a = w * q[3];

					for (int k = 0; k < 3; k++)
						sum[k] += q[k] * a;
					sum[3] += a;
					area += w;
				}
			}
			for (int k = 0; k < 3; k++)
				p[k] = (unsigned char)lround(sum[3] > 0 ? sum[k] / sum[3] : 0);
			p[3] = (unsigned char)lround(area > 0 ? sum[3] / area : 0);
		}
	}
	return 1;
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

		p[c] = (unsigned char)lroundf(v * CHANNEL_MAX);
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
	int width = x1 - x0;

	if (layer == NULL || x0 >= x1 || y0 >= y1)
		return;
	markDrawn(raster, x0, y0, x1, y1);
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			float amount = coverage ? fminf(coverage[(size_t)(y - y0) * (size_t)width + (size_t)(x - x0)], 1) : 1;
			float s[4], p[4];

			if (clipped)
				amount *= SX_ClipMaskAt(clip, x, y);
			if (amount <= 0)
				continue;
			sourceAt(source, x, y, s);
			amount *= s[3] * source->alpha;
			if (amount <= 0)
				continue;
			readPixel(layer, x, y, p);
			composite(p, s, amount, source->blend);
			writePixel(layer, x, y, p);
		}
	}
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

/* an image placed upright: averaged down (or up) to the pixels it covers, its corners on whole pixels */
static void drawUpright(RasterDevice *raster, const Pixels *image, SXMatrix m, Source *source)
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
	} else if (scalePixels(image, (int)(right - left), (int)(bottom - top), &scaled)) {
		source->image = &scaled;
	} else {
		raster->failed = 1;
		return;
	}
	paintArea(raster, x0, y0, x1, y1, NULL, 1, source);
	free(scaled.rgba);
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
	image = sourcePixels(raster, drawn, hypot(toDevice.a, toDevice.b), hypot(toDevice.c, toDevice.d), &own);
	if (image == NULL)
		return;
	source.image = image;
	if (isUpright(toDevice) && fabs(toDevice.a * toDevice.d) <= MAX_SCALED_PIXELS) {
		drawUpright(raster, image, toDevice, &source);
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
	SX_ClipMask clip = { 0, 0, 0, 0, NULL };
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
