/*
 * docraster.c -- the raster device: what a page draws, as pixels of an RImage
 *
 * Every operation comes down to the same step. A shape gives the coverage
 * of each device pixel (path.c's rasterizer); times the coverage of the
 * clip and the paint's constant alpha, that is how much of the source
 * reaches the pixel; the paint gives the source's colour there (a colour,
 * a gradient, a pattern tile, an image); and the source goes onto the
 * layer being drawn by its blend mode and source-over compositing, the
 * transparency model of PDF (ISO 32000-2, 11.3), which CSS Compositing
 * and Blending Level 1 shares.
 *
 * Layers: the target, white paper, and one transparent RGBA layer the
 * target's size for each open group. Closing a group puts its layer onto
 * the one below as a single source, with the group's alpha and blend
 * mode. Its contents were clipped as they were drawn, by every clip open
 * when the group began (clips nest within groups), so the clip is not
 * applied again: an edge pixel would be dimmed twice.
 *
 * Clips: a stack of masks, each the clip below it times the coverage of
 * a path, over the pixels that path reaches.
 *
 * Glyphs are their outlines (docfont.c) filled by the nonzero rule.
 *
 * Strokes are built in the path's user space and taken to the device
 * after, so a matrix that stretches one way gives the pen the shape PDF
 * gives it.
 *
 * An image (W_GraphicsImage) is decoded here the first time it is drawn,
 * by wraster, and kept in it: a raster picture once, a vector one (SVG)
 * rendered at the size it comes to on the device, again when that
 * changes; an image of pixels is used as it is. A pattern's tile is an
 * image too, filling the unit square of its space.
 *
 * Images placed upright (no rotation or shear, every page that is a
 * picture) are scaled with RSmoothScaleImage, which averages every
 * source pixel under each target pixel, when that scaled copy is not
 * too large. Others (and those) are a parallelogram filled with the
 * image sampled under the centre of each pixel, bilinearly: only the
 * pixels the clip lets through.
 *
 * Colour arithmetic is in floats from 0 to 1, alpha not premultiplied,
 * as the pixels of an RImage are kept.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterdeviceP.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* the colour of a page nothing has been drawn on */
static const RColor paperColor = { 0xff, 0xff, 0xff, 0xff };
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
static float blendChannel(W_BlendMode mode, float b, float s)
{
	switch (mode) {
	case W_BlendMultiply:
		return multiply(b, s);
	case W_BlendScreen:
		return screen(b, s);
	case W_BlendOverlay:
		return hardLight(s, b);
	case W_BlendDarken:
		return fminf(b, s);
	case W_BlendLighten:
		return fmaxf(b, s);
	case W_BlendColorDodge:
		if (b <= 0)
			return 0;
		return s >= 1 ? 1 : fminf(1, b / (1 - s));
	case W_BlendColorBurn:
		if (b >= 1)
			return 1;
		return s <= 0 ? 0 : 1 - fminf(1, (1 - b) / s);
	case W_BlendHardLight:
		return hardLight(b, s);
	case W_BlendSoftLight:
		return softLight(b, s);
	case W_BlendDifference:
		return fabsf(b - s);
	case W_BlendExclusion:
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
static void blend(W_BlendMode mode, const float b[3], const float s[3], float out[3])
{
	int i;

	switch (mode) {
	case W_BlendHue:
		memcpy(out, s, sizeof(float) * 3);
		setSaturation(out, saturation(b));
		setLuminosity(out, luminosity(b));
		break;
	case W_BlendSaturation:
		memcpy(out, b, sizeof(float) * 3);
		setSaturation(out, saturation(s));
		setLuminosity(out, luminosity(b));
		break;
	case W_BlendColor:
		memcpy(out, s, sizeof(float) * 3);
		setLuminosity(out, luminosity(b));
		break;
	case W_BlendLuminosity:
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
static void composite(float p[4], const float s[3], float sa, W_BlendMode mode)
{
	float ba = p[3], oa = sa + ba * (1 - sa), mixed[3];

	if (oa <= 0)
		return;
	if (mode == W_BlendNormal)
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
/* Images: decoded here, kept in the image                            */
/* ------------------------------------------------------------------ */

/*
 * The largest raster image decoded: one whose header says more pixels is
 * taken as broken (a few bytes may ask for gigabytes); a photograph of a
 * current camera fits
 */
#define MAX_IMAGE_PIXELS (64.0 * 1024 * 1024)
/* the largest rendering of a vector image: the renderer works in floats, 16 bytes a pixel; larger ones scaled up */
#define MAX_VECTOR_PIXELS (4.0 * 1024 * 1024)

/* what this device keeps of an image it decoded */
typedef struct {
	RImage *pixels;		/* NULL: not decoded (yet, or it could not be) */
	int vector;		/* rendered at the size drawn: pixels are of the last size */
	int tried;		/* a raster image: decoding was tried */
} Decoded;

/* the key of what this device decodes into an image */
static const char rasterDecoder;

static void freeDecoded(void *data)
{
	Decoded *decoded = data;

	if (decoded->pixels)
		RReleaseImage(decoded->pixels);
	free(decoded);
}

/* the pixels of image's own (RGBA) as an RImage */
static RImage *pixelImage(const W_GraphicsImage *image)
{
	RImage *pixels = RCreateImage((unsigned)image->width, (unsigned)image->height, 1);

	if (pixels)
		memcpy(pixels->data, image->rgba, (size_t)image->width * (size_t)image->height * 4);
	return pixels;
}

/*
 * The pixels image is drawn from when it comes to width x height device
 * pixels: a raster picture's own, a vector one rendered at that size.
 * NULL when it cannot be read. The image keeps them until it is cleared
 * or drawn at another size.
 */
static RImage *imagePixels(W_GraphicsImage *image, double width, double height)
{
	Decoded *decoded = image->decoded;
	const char *format;

	if (image->decoder != &rasterDecoder) {
		if (image->decoded && image->freeDecoded)
			image->freeDecoded(image->decoded);
		decoded = calloc(1, sizeof(Decoded));
		image->decoded = decoded;
		image->decoder = decoded ? &rasterDecoder : NULL;
		image->freeDecoded = freeDecoded;
		if (decoded == NULL)
			return NULL;
		format = image->bytes ? RGetImageDataFormat(image->bytes, image->size) : NULL;
		decoded->vector = format && strcmp(format, "SVG") == 0;
	}
	if (image->rgba) {
		if (!decoded->pixels)
			decoded->pixels = pixelImage(image);
		return decoded->pixels;
	}
	if (image->bytes == NULL)
		return NULL;
	if (decoded->vector) {
		int w, h;

		if (!(width > 0 && height > 0))
			return NULL;
		if (width * height > MAX_VECTOR_PIXELS) {
			double s = sqrt(MAX_VECTOR_PIXELS / (width * height));

			width *= s;
			height *= s;
		}
		w = (int)fmax(1, ceil(width));
		h = (int)fmax(1, ceil(height));
		if (decoded->pixels && (int)decoded->pixels->width == w && (int)decoded->pixels->height == h)
			return decoded->pixels;
		if (decoded->pixels)
			RReleaseImage(decoded->pixels);
		decoded->pixels = RRenderSVG((const char *)image->bytes, image->size, w, h);
		return decoded->pixels;
	}
	if (!decoded->tried) {
		int w, h;

		decoded->tried = 1;
		if (!RGetImageDataSize(image->bytes, image->size, &w, &h) || (double)w * h <= MAX_IMAGE_PIXELS)
			decoded->pixels = RDecodeImageData(image->bytes, image->size);
	}
	return decoded->pixels;
}


/* ------------------------------------------------------------------ */
/* The context's vocabulary (graphicsP.h) in libwings' (WPath.h)      */
/* ------------------------------------------------------------------ */

static W_Matrix wingsMatrix(SX_Matrix m)
{
	return (W_Matrix){ m.a, m.b, m.c, m.d, m.e, m.f };
}

/* m, a map to the page, taken on to the device's pixels */
static W_Matrix toDeviceOf(const W_DocDevice *device, SX_Matrix m)
{
	return W_MatrixMultiply(wingsMatrix(device->pageToDevice), wingsMatrix(m));
}

static W_Color wingsColor(SX_Color c)
{
	return (W_Color){ c.r, c.g, c.b, c.a };
}

static W_FillRule wingsFillRule(SX_FillRule rule)
{
	return rule == SX_FillEvenOdd ? W_FillEvenOdd : W_FillNonZero;
}

/* the path said again to libwings: the same verbs, the same points */
static void wingsPath(const SX_Path *path, W_Path *out)
{
	const double *p = path->coordinates;

	W_InitPath(out);
	for (int i = 0; i < path->verbCount; i++)
		switch ((SX_PathVerb)path->verbs[i]) {
		case SX_VerbMove:
			W_PathMoveTo(out, p[0], p[1]);
			p += 2;
			break;
		case SX_VerbLine:
			W_PathLineTo(out, p[0], p[1]);
			p += 2;
			break;
		case SX_VerbCubic:
			W_PathCubicTo(out, p[0], p[1], p[2], p[3], p[4], p[5]);
			p += 6;
			break;
		case SX_VerbClose:
			W_PathClose(out);
			break;
		}
}

static void wingsGradient(const SX_Gradient *g, W_Gradient *out)
{
	memset(out, 0, sizeof(*out));
	out->radial = g->radial;
	out->x1 = g->x1, out->y1 = g->y1, out->x2 = g->x2, out->y2 = g->y2;
	out->cx = g->cx, out->cy = g->cy, out->r = g->r, out->fx = g->fx, out->fy = g->fy;
	out->spread = g->spread == SX_SpreadReflect ? W_SpreadReflect : g->spread == SX_SpreadRepeat ? W_SpreadRepeat
												  : W_SpreadPad;
	out->stopCount = g->stopCount < W_GRADIENT_STOPS_MAX ? g->stopCount : W_GRADIENT_STOPS_MAX;
	for (int i = 0; i < out->stopCount; i++) {
		out->stops[i].offset = g->stops[i].offset;
		out->stops[i].color = wingsColor(g->stops[i].color);
	}
}

static void wingsStroke(const SX_StrokeStyle *s, W_StrokeStyle *out)
{
	memset(out, 0, sizeof(*out));
	out->width = s->width;
	out->cap = s->cap == SX_CapRound ? W_CapRound : s->cap == SX_CapSquare ? W_CapSquare : W_CapButt;
	out->join = s->join == SX_JoinRound ? W_JoinRound : s->join == SX_JoinBevel ? W_JoinBevel : W_JoinMiter;
	out->miterLimit = s->miterLimit;
	out->dash = s->dash;
	out->dashCount = s->dashCount;
	out->dashOffset = s->dashOffset;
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
	W_Color color;
	const W_Gradient *gradient;	/* gradients: ownGradient */
	W_Gradient ownGradient;		/* the paint's, in libwings' words */
	const RImage *image;
	W_Matrix deviceToSource;	/* device pixels to the gradient's space, the image's pixels or the tile's square */
	W_Matrix tileToGradient;	/* a gradient tile: its square to the gradient's space */
	int left, top;			/* pixels: the device pixel of the image's top left one */
	float alpha;
	W_BlendMode blend;
} Source;

static int channels(const RImage *image)
{
	return image->format == RRGBAFormat ? 4 : 3;
}

static void readPixel(const RImage *image, int x, int y, float out[4])
{
	const unsigned char *p = image->data + ((size_t)y * (size_t)image->width + (size_t)x) * (size_t)channels(image);

	for (int c = 0; c < 3; c++)
		out[c] = p[c] / CHANNEL_MAX;
	out[3] = channels(image) == 4 ? p[3] / CHANNEL_MAX : 1;
}

static void writePixel(RImage *image, int x, int y, const float in[4])
{
	unsigned char *p = image->data + ((size_t)y * (size_t)image->width + (size_t)x) * (size_t)channels(image);

	for (int c = 0; c < channels(image); c++) {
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
static void sample(const RImage *image, double u, double v, int wrap, float out[4])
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

/* the source's colour and alpha at device pixel (x, y) */
static void sourceAt(const Source *source, int x, int y, float out[4])
{
	double u, v;

	if (source->kind == SourceSolid) {
		out[0] = source->color.r;
		out[1] = source->color.g;
		out[2] = source->color.b;
		out[3] = source->color.a;
		return;
	}
	if (source->kind == SourcePixels) {
		readPixel(source->image, x - source->left, y - source->top, out);
		return;
	}
	W_MatrixApply(source->deviceToSource, x + PIXEL_CENTRE, y + PIXEL_CENTRE, &u, &v);
	if (source->kind == SourceGradientTile)
		W_MatrixApply(source->tileToGradient, u - floor(u), v - floor(v), &u, &v);
	if (source->kind == SourceGradient || source->kind == SourceGradientTile) {
		W_Color c = W_GradientColorAt(source->gradient, u, v);

		out[0] = c.r;
		out[1] = c.g;
		out[2] = c.b;
		out[3] = c.a;
		return;
	}
	sample(source->image, u, v, source->kind == SourceTile, out);
}

/* the source a paint gives; 0 when there is nothing to draw (a gradient or tile flattened to a line) */
static int paintSource(const W_DocDevice *device, const W_DocPaint *paint, Source *source)
{
	W_Matrix toDevice = toDeviceOf(device, paint->paintToPage);

	memset(source, 0, sizeof(*source));
	source->alpha = (float)paint->alpha;
	source->blend = paint->blend;
	switch (paint->kind) {
	case W_PaintSolid:
		source->kind = SourceSolid;
		source->color = wingsColor(paint->color);
		return 1;
	case W_PaintGradient:
		if (paint->gradient == NULL)
			return 0;
		source->kind = SourceGradient;
		wingsGradient(paint->gradient, &source->ownGradient);
		source->gradient = &source->ownGradient;
		return source->gradient->stopCount > 0
		    && W_MatrixInverse(toDevice, &source->deviceToSource);
	case W_PaintPattern: {
		const RImage *tile;
		W_Matrix inverse;

		if (paint->tile == NULL && paint->gradient != NULL) {
			/* a gradient seen through the tile's square, each pixel's centre wrapped into it */
			source->kind = SourceGradientTile;
			wingsGradient(paint->gradient, &source->ownGradient);
			source->gradient = &source->ownGradient;
			return source->gradient->stopCount > 0 && W_MatrixInverse(toDevice, &source->deviceToSource)
			    && W_MatrixInverse(wingsMatrix(paint->gradientToTile), &source->tileToGradient);
		}
		/* the tile fills the unit square of its space: its pixels at the size that square comes to */
		if (paint->tile == NULL || !W_MatrixInverse(toDevice, &inverse))
			return 0;
		tile = imagePixels(paint->tile, hypot(toDevice.a, toDevice.b), hypot(toDevice.c, toDevice.d));
		if (tile == NULL || tile->width == 0 || tile->height == 0)
			return 0;
		source->kind = SourceTile;
		source->image = tile;
		source->deviceToSource = W_MatrixMultiply((W_Matrix){ tile->width, 0, 0, tile->height, 0, 0 }, inverse);
		return 1;
	}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

static const W_ClipMask *currentClip(const W_RasterDevice *raster)
{
	return raster->clipCount ? &raster->clips[raster->clipCount - 1] : &raster->page;
}

/* the layer drawn into: the innermost group's, or the target; NULL while drawing is held back */
static RImage *currentLayer(const W_RasterDevice *raster)
{
	if (raster->lostClips || raster->lostGroups)
		return NULL;
	return raster->groupCount ? raster->groups[raster->groupCount - 1].layer : raster->target;
}

/* the rectangle cut to the clip's; 0 when nothing of it is left */
static int clipRectangle(const W_RasterDevice *raster, int *x0, int *y0, int *x1, int *y1)
{
	const W_ClipMask *clip = currentClip(raster);

	*x0 = *x0 > clip->x0 ? *x0 : clip->x0;
	*y0 = *y0 > clip->y0 ? *y0 : clip->y0;
	*x1 = *x1 < clip->x1 ? *x1 : clip->x1;
	*y1 = *y1 < clip->y1 ? *y1 : clip->y1;
	return *x0 < *x1 && *y0 < *y1;
}

/* the pixels drawn into the innermost group grow to take in the rectangle */
static void markDrawn(W_RasterDevice *raster, int x0, int y0, int x1, int y1)
{
	W_RasterGroup *group;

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
static void paintArea(W_RasterDevice *raster, int x0, int y0, int x1, int y1, const float *coverage, int clipped,
		      const Source *source)
{
	RImage *layer = currentLayer(raster);
	const W_ClipMask *clip = currentClip(raster);
	int width = x1 - x0;

	if (layer == NULL || x0 >= x1 || y0 >= y1)
		return;
	markDrawn(raster, x0, y0, x1, y1);
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			float amount = coverage ? fminf(coverage[(size_t)(y - y0) * (size_t)width + (size_t)(x - x0)], 1) : 1;
			float s[4], p[4];

			if (clipped)
				amount *= W_ClipMaskAt(clip, x, y);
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
static float *clippedCoverage(const W_RasterDevice *raster, const W_FlatPath *flat, W_FillRule rule, int *x0,
			      int *y0, int *x1, int *y1, int *ranOut)
{
	int rowMin, rowMax;
	float *coverage;

	*ranOut = flat->failed;
	if (flat->failed || !W_FlatPathPixelBounds(flat, x0, y0, x1, y1) || !clipRectangle(raster, x0, y0, x1, y1))
		return NULL;
	coverage = W_FlatPathCoverageIn(flat, *x0, *y0, *x1 - *x0, *y1 - *y0, rule, &rowMin, &rowMax);
	*ranOut = coverage == NULL;
	return coverage;
}

static void fillFlat(W_RasterDevice *raster, const W_FlatPath *flat, W_FillRule rule, const Source *source)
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

static void rasterFillPath(W_DocDevice *device, const SX_Path *path, SX_Matrix ctm, SX_FillRule rule,
			   const W_DocPaint *paint)
{
	W_RasterDevice *raster = (W_RasterDevice *)device;
	W_FlatPath flat;
	W_Path said;
	Source source;

	if (currentLayer(raster) == NULL || !paintSource(device, paint, &source))
		return;
	wingsPath(path, &said);
	W_FlattenPath(&said, toDeviceOf(device, ctm), FLATTEN_TOLERANCE, &flat);
	W_FreePath(&said);
	fillFlat(raster, &flat, wingsFillRule(rule), &source);
	W_FreeFlatPath(&flat);
}

static void rasterStrokePath(W_DocDevice *device, const SX_Path *path, SX_Matrix ctm, const SX_StrokeStyle *style,
			     const W_DocPaint *paint)
{
	W_RasterDevice *raster = (W_RasterDevice *)device;
	W_Matrix toDevice = toDeviceOf(device, ctm);
	double stretch = W_MatrixMaxStretch(toDevice), scale = W_MatrixScale(toDevice);
	W_StrokeStyle pen;
	W_FlatPath line, outline;
	W_Path said;
	Source source;

	if (currentLayer(raster) == NULL || !(scale > 0) || !paintSource(device, paint, &source))
		return;
	wingsStroke(style, &pen);
	if (pen.width <= 0)
		pen.width = HAIRLINE_PIXELS / scale;
	pen.pixelsPerUnit = stretch;
	/* built in user space, within the tolerance once the most stretched way is taken to the device */
	wingsPath(path, &said);
	W_FlattenPath(&said, W_IdentityMatrix, FLATTEN_TOLERANCE / stretch, &line);
	W_FreePath(&said);
	W_InitFlatPath(&outline);
	W_StrokeFlatPath(&line, &pen, &outline);
	W_TransformFlatPath(&outline, toDevice);
	fillFlat(raster, &outline, W_FillNonZero, &source);
	W_FreeFlatPath(&line);
	W_FreeFlatPath(&outline);
}

static int isUpright(W_Matrix m)
{
	return fabs(m.b) < UPRIGHT_TOLERANCE && fabs(m.c) < UPRIGHT_TOLERANCE && m.a > 0 && m.d > 0;
}

/* an image placed upright: averaged down (or up) to the pixels it covers, its corners on whole pixels */
static void drawUpright(W_RasterDevice *raster, RImage *image, W_Matrix m, Source *source)
{
	double left = fmax(fmin(round(m.e), INT32_MAX), INT32_MIN), top = fmax(fmin(round(m.f), INT32_MAX), INT32_MIN);
	double right = fmax(fmin(round(m.e + m.a), INT32_MAX), INT32_MIN);
	double bottom = fmax(fmin(round(m.f + m.d), INT32_MAX), INT32_MIN);
	int x0 = (int)left, y0 = (int)top, x1 = (int)right, y1 = (int)bottom;
	RImage *scaled;

	if (x1 <= x0 || y1 <= y0)
		return;
	source->kind = SourcePixels;
	source->left = x0;
	source->top = y0;
	if (!clipRectangle(raster, &x0, &y0, &x1, &y1))
		return;
	if (right - left == image->width && bottom - top == image->height)
		scaled = RRetainImage(image);
	else
		scaled = RSmoothScaleImage(image, (unsigned)(right - left), (unsigned)(bottom - top));
	if (scaled == NULL) {
		raster->failed = 1;
		return;
	}
	source->image = scaled;
	paintArea(raster, x0, y0, x1, y1, NULL, 1, source);
	RReleaseImage(scaled);
}

static void rasterDrawImage(W_DocDevice *device, W_GraphicsImage *drawn, SX_Matrix placement, double alpha,
			    W_BlendMode mode)
{
	W_RasterDevice *raster = (W_RasterDevice *)device;
	W_Matrix toDevice = toDeviceOf(device, placement), inverse;
	Source source = { .alpha = (float)alpha, .blend = mode };
	RImage *image;

	if (currentLayer(raster) == NULL || drawn == NULL)
		return;
	image = imagePixels(drawn, hypot(toDevice.a, toDevice.b), hypot(toDevice.c, toDevice.d));
	source.image = image;
	if (image == NULL || image->width <= 0 || image->height <= 0)
		return;
	if (isUpright(toDevice) && fabs(toDevice.a * toDevice.d) <= MAX_SCALED_PIXELS) {
		drawUpright(raster, image, toDevice, &source);
	} else if (W_MatrixInverse(toDevice, &inverse)) {
		W_Path square;
		W_FlatPath flat;
		W_Matrix toPixels = { image->width, 0, 0, image->height, 0, 0 };

		source.kind = SourceImage;
		source.deviceToSource = W_MatrixMultiply(toPixels, inverse);
		W_InitPath(&square);
		W_PathRectangle(&square, 0, 0, 1, 1);
		W_FlattenPath(&square, toDevice, FLATTEN_TOLERANCE, &flat);
		fillFlat(raster, &flat, W_FillNonZero, &source);
		W_FreeFlatPath(&flat);
		W_FreePath(&square);
	}
}

static void rasterPushClip(W_DocDevice *device, const SX_Path *path, SX_Matrix ctm, SX_FillRule rule)
{
	W_Path said;
	W_RasterDevice *raster = (W_RasterDevice *)device;
	const W_ClipMask *outer = currentClip(raster);
	W_ClipMask clip = { 0, 0, 0, 0, NULL };
	W_FlatPath flat;
	int x0, y0, x1, y1, ranOut = 0;

	if (raster->lostClips || raster->lostGroups) {
		raster->lostClips++;
		return;
	}
	if (raster->clipCount == raster->clipCapacity) {
		int capacity = raster->clipCapacity ? raster->clipCapacity * 2 : CLIPS_FIRST_CAPACITY;
		W_ClipMask *grown = realloc(raster->clips, sizeof(W_ClipMask) * (size_t)capacity);

		if (grown == NULL) {
			raster->failed = 1;
			raster->lostClips++;
			return;
		}
		raster->clips = grown;
		raster->clipCapacity = capacity;
		outer = currentClip(raster);
	}
	wingsPath(path, &said);
	W_FlattenPath(&said, toDeviceOf(device, ctm), FLATTEN_TOLERANCE, &flat);
	W_FreePath(&said);
	if (flat.failed) {
		ranOut = 1;
	} else if (W_FlatPathPixelBounds(&flat, &x0, &y0, &x1, &y1) && clipRectangle(raster, &x0, &y0, &x1, &y1)) {
		/* the path's coverage over the pixels both it and the outer clip reach, times the outer clip */
		if (!W_InitClipMask(&clip, x0, y0, x1, y1) || !W_ClipMaskAddPath(&clip, &flat, wingsFillRule(rule)))
			ranOut = 1;
		else
			W_ClipMaskIntersect(&clip, outer);
	}
	/* else the path covers nothing the outer clip lets through: an empty rectangle, nothing passes */
	W_FreeFlatPath(&flat);
	if (ranOut) {
		/* a clip that cannot be kept: nothing is drawn until it closes */
		W_FreeClipMask(&clip);
		raster->failed = 1;
		raster->lostClips++;
		return;
	}
	raster->clips[raster->clipCount++] = clip;
}

static void rasterPopClip(W_DocDevice *device)
{
	W_RasterDevice *raster = (W_RasterDevice *)device;

	if (raster->lostClips) {
		raster->lostClips--;
		return;
	}
	if (raster->clipCount == 0)
		return;
	W_FreeClipMask(&raster->clips[--raster->clipCount]);
}

static void rasterBeginGroup(W_DocDevice *device, double alpha, W_BlendMode mode)
{
	W_RasterDevice *raster = (W_RasterDevice *)device;
	W_RasterGroup group = { NULL, 0, 0, 0, 0, alpha, mode };

	if (raster->lostClips || raster->lostGroups) {
		raster->lostGroups++;
		return;
	}
	if (raster->groupCount == raster->groupCapacity) {
		int capacity = raster->groupCapacity ? raster->groupCapacity * 2 : GROUPS_FIRST_CAPACITY;
		W_RasterGroup *grown = realloc(raster->groups, sizeof(W_RasterGroup) * (size_t)capacity);

		if (grown == NULL) {
			raster->failed = 1;
			raster->lostGroups++;
			return;
		}
		raster->groups = grown;
		raster->groupCapacity = capacity;
	}
	group.layer = RCreateImage((unsigned)raster->target->width, (unsigned)raster->target->height, 1);
	if (group.layer == NULL) {
		raster->failed = 1;
		raster->lostGroups++;
		return;
	}
	memset(group.layer->data, 0, (size_t)group.layer->width * (size_t)group.layer->height * 4);
	raster->groups[raster->groupCount++] = group;
}

static void rasterEndGroup(W_DocDevice *device)
{
	W_RasterDevice *raster = (W_RasterDevice *)device;
	W_RasterGroup group;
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
	source.image = group.layer;
	source.alpha = (float)group.alpha;
	source.blend = group.blend;
	/* its contents were clipped as they were drawn */
	paintArea(raster, group.x0, group.y0, group.x1, group.y1, NULL, 0, &source);
	RReleaseImage(group.layer);
}

static void rasterFillGlyph(W_DocDevice *device, W_DocFont *font, unsigned glyph, SX_Matrix glyphToPage,
			    const W_DocPaint *paint, const char *text)
{
	double advance;
	const SX_Path *outline = W_DocFontGlyph(font, glyph, &advance);

	(void)text;		/* pixels keep no text */
	if (outline)
		rasterFillPath(device, outline, glyphToPage, SX_FillNonZero, paint);
}

/* pixels keep no links */
static const W_DocDeviceOps rasterOps = {
	.fillPath = rasterFillPath,
	.strokePath = rasterStrokePath,
	.drawImage = rasterDrawImage,
	.pushClip = rasterPushClip,
	.popClip = rasterPopClip,
	.beginGroup = rasterBeginGroup,
	.endGroup = rasterEndGroup,
	.fillGlyph = rasterFillGlyph,
};

void W_InitRasterDevice(W_RasterDevice *raster, RImage *target, double pixelsPerPoint)
{
	memset(raster, 0, sizeof(*raster));
	raster->device.ops = &rasterOps;
	raster->device.pageToDevice = (SX_Matrix){ pixelsPerPoint, 0, 0, pixelsPerPoint, 0, 0 };
	raster->target = target;
	raster->page.x1 = target->width;
	raster->page.y1 = target->height;
	RClearImage(target, &paperColor);
}

int W_FinishRasterDevice(W_RasterDevice *raster)
{
	/* what a page left open: its groups go onto the page as they would have */
	raster->lostClips = 0;
	while (raster->lostGroups || raster->groupCount)
		rasterEndGroup(&raster->device);
	while (raster->clipCount)
		rasterPopClip(&raster->device);
	free(raster->clips);
	free(raster->groups);
	raster->clips = NULL;
	raster->groups = NULL;
	raster->clipCapacity = raster->groupCapacity = 0;
	return !raster->failed;
}
