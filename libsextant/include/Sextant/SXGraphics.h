/*
 * SXGraphics.h -- Sextant's graphics context: what draws a page, wherever it goes
 *
 * The device every drawing goes through: the layout of the web engine
 * paints its boxes with it, and the formats of the document engine draw
 * their pages with it. Its operations are those of the PDF imaging model
 * (ISO 32000-2, chapters 8 and 11), which also hold SVG, XPS, PostScript
 * and CSS: paths filled or stroked with a paint, images, clips,
 * transparency groups, glyphs, and the links of a page.
 *
 * The engine only describes, in its own vocabulary (matrices, paths,
 * strokes, colors, gradients, images, fonts asked through an
 * interface): whoever embeds it implements the devices that draw (pixels,
 * PDF, PostScript) and the fonts it draws with.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXGRAPHICS_H
#define SEXTANT_SXGRAPHICS_H

#include <stddef.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/* ------------------------------------------------------------------ */
/* The vocabulary: geometry, paths, strokes, colors, gradients        */
/* (graphics/graphics.c)                                              */
/* ------------------------------------------------------------------ */

/*
 * What the context says, in its own words: whoever draws turns them into
 * its own (a raster device into its rasterizer's).
 * Only what is described lives here: no path is flattened, filled or
 * stroked, no gradient sampled.
 */

/* an affine map, as PDF and SVG write it: x' = a x + c y + e, y' = b x + d y + f */
typedef struct {
	double a, b, c, d, e, f;
} SXMatrix;

extern const SXMatrix SXIdentityMatrix;

/* m after n: a point through n, then through m */
SXMatrix SXMatrixMultiply(SXMatrix m, SXMatrix n);
/* the inverse in *inverse; 0 when m flattens the plane and has none */
int SXMatrixInverse(SXMatrix m, SXMatrix *inverse);
void SXMatrixApply(SXMatrix m, double x, double y, double *outX, double *outY);

typedef enum {
	SXVerbMove,		/* x, y */
	SXVerbLine,		/* x, y */
	SXVerbCubic,		/* x1, y1, x2, y2, x3, y3: a cubic Bézier curve */
	SXVerbClose		/* back to where the subpath began */
} SXPathVerb;

/* a path as it was said: its verbs and their points, in user space */
typedef struct {
	unsigned char *verbs;	/* SXPathVerb */
	int verbCount, verbCapacity;
	double *coordinates;	/* each verb's, in order */
	int coordinateCount, coordinateCapacity;
	double x, y;		/* the current point */
	double startX, startY;	/* where the current subpath began */
} SXPath;

void SXInitPath(SXPath *path);
void SXFreePath(SXPath *path);
void SXPathMoveTo(SXPath *path, double x, double y);
/* a line or curve with no subpath begun begins one at the current point */
void SXPathLineTo(SXPath *path, double x, double y);
void SXPathCubicTo(SXPath *path, double x1, double y1, double x2, double y2, double x3, double y3);
/* the subpath closed; nothing on an empty path */
void SXPathClose(SXPath *path);
/* a closed rectangle, clockwise from (x, y) in a y-down space */
void SXPathRectangle(SXPath *path, double x, double y, double width, double height);

typedef enum {
	SXFillNonZero,
	SXFillEvenOdd
} SXFillRule;

typedef enum {
	SXCapButt,
	SXCapRound,
	SXCapSquare
} SXLineCap;

typedef enum {
	SXJoinMiter,
	SXJoinRound,
	SXJoinBevel
} SXLineJoin;

/* how a path is stroked, its lengths in user space (ISO 32000-2, 8.4.3) */
typedef struct {
	double width;		/* 0: the thinnest line the device draws */
	SXLineCap cap;
	SXLineJoin join;
	double miterLimit;	/* the longest miter, as a multiple of the width */
	const double *dash;	/* on and off lengths; NULL or all zero: solid */
	int dashCount;
	double dashOffset;
} SXStrokeStyle;

typedef struct {
	float r, g, b, a;	/* sRGB, 0 to 1, alpha not premultiplied */
} SXColor;

/*
 * A step of a filter on a group (Filter Effects 1): its pixels' colors
 * through a matrix, blurred, or with a shadow of their shape under them.
 */
typedef enum {
	SXFilterColorMatrix,	/* each pixel's r, g, b, a (sRGB, 0 to 1, not premultiplied) times matrix, clamped */
	SXFilterBlur,		/* a Gaussian blur of standard deviation radius */
	SXFilterShadow		/* the shape's shadow, of color, blurred by radius, moved by dx, dy, under it */
} SXFilterKind;

typedef struct {
	SXFilterKind kind;
	double matrix[20];	/* rows r, g, b, a of five: four factors and a constant */
	double radius;		/* in user space */
	double dx, dy;		/* in user space */
	SXColor color;
} SXFilter;

typedef enum {
	SXSpreadPad,		/* the end colors go on */
	SXSpreadReflect,	/* the gradient goes back and forth */
	SXSpreadRepeat		/* the gradient starts again */
} SXGradientSpread;

#define SX_GRADIENT_STOPS_MAX 64

typedef struct {
	double offset;		/* 0 to 1, never below the previous stop's */
	SXColor color;
} SXGradientStop;

/* a gradient in its own space: along a line, or from a focal point out to a circle */
typedef struct {
	int radial;
	double x1, y1, x2, y2;		/* linear: from (x1, y1) to (x2, y2) */
	double cx, cy, r, fx, fy;	/* radial: the end circle and the focal point */
	SXGradientSpread spread;
	SXGradientStop stops[SX_GRADIENT_STOPS_MAX];
	int stopCount;			/* at least one */
} SXGradient;

/* ------------------------------------------------------------------ */
/* Fonts: what the context asks of one                                */
/* ------------------------------------------------------------------ */

/* what text is set with besides the outlines, in ems (font units over units per em), 0 where the font does not say */
typedef struct {
	double ascent, descent;		/* how far the font reaches above the baseline and below it (negative) */
	double lineGap;
	double subscriptOffset, superscriptOffset;
	double strikeoutSize, strikeoutPosition;
	double xHeight, capHeight;
	double underlinePosition, underlineThickness;	/* its position below the baseline negative */
} SXFontMetrics;

typedef struct SXFont SXFont;

/* a value asked of an axis of a variable font: its tag ("wght", "wdth", "slnt"...) and where on the axis */
typedef struct {
	char tag[4];
	double value;
} SXFontVariation;

typedef struct {
	/* the glyph of a Unicode character, 0 when the font has none */
	unsigned (*glyphIndex)(SXFont *font, unsigned codepoint);
	/*
	 * The outline of a glyph in ems (one unit an em, y up, the pen at
	 * the origin on the baseline) and its advance in ems; NULL when the
	 * font has no such glyph. Valid while the font lives.
	 */
	const SXPath *(*glyph)(SXFont *font, unsigned glyph, double *advance);
	void (*metrics)(SXFont *font, SXFontMetrics *metrics);
	/*
	 * A variable font at the values given of its axes (the others at
	 * their defaults): a font of its own, closed with the platform's
	 * closeFont before this one is; NULL when the font has no axes. NULL
	 * for a font that never varies.
	 */
	SXFont *(*instance)(SXFont *font, const SXFontVariation *values, int count);
} SXFontOps;

/*
 * A font: whoever makes it (a platform for the installed fonts, a
 * document format for the ones it embeds) fills in its operations and
 * keeps it alive while anything draws with it. The context only asks.
 */
struct SXFont {
	const SXFontOps *ops;
};

static inline unsigned SXFontGlyphIndex(SXFont *font, unsigned codepoint)
{
	return font->ops->glyphIndex(font, codepoint);
}

static inline const SXPath *SXFontGlyph(SXFont *font, unsigned glyph, double *advance)
{
	return font->ops->glyph(font, glyph, advance);
}

static inline void SXGetFontMetrics(SXFont *font, SXFontMetrics *metrics)
{
	font->ops->metrics(font, metrics);
}

/* ------------------------------------------------------------------ */
/* Devices                                                            */
/* ------------------------------------------------------------------ */

/*
 * Whatever draws a page (the layout of a web page, a format of the
 * document engine) draws it through a device, without knowing where the
 * page goes: pixels (the raster device), text, links, and later PDF or
 * PostScript. The operations are those of the PDF imaging model (ISO
 * 32000-2, chapter 8 and 11), which also hold SVG, XPS, PostScript and
 * CSS: paths filled or stroked with a paint, images, clips, and
 * transparency groups, and glyphs.
 *
 * Page coordinates are points, y down. Every operation takes the matrix
 * from its own (user) space to the page; device->pageToDevice takes the
 * page to the device's own.
 */

typedef struct SXDevice SXDevice;

/*
 * A link of a page: where it is clicked and where it leads. A web page
 * gives also the areas of the elements that take input (a form's
 * controls): element one of them, uri NULL and page -1, leading nowhere.
 */
typedef struct {
	double x0, y0, x1, y1;	/* its area, page points from the top left corner, y down */
	const char *uri;	/* a web address, a mail address, a file; NULL: a place of the same document */
	int page;		/* uri NULL: the page of that place (0 the first); -1 none (a control's area) */
	double x, y;		/* and its point, page points; negative: the page's top left */
	/* the element it is of (SXDOM.h's SXNode; a web page's: the a, or the control), NULL not known */
	const struct SXNode *element;
} SXLink;

/* how a color goes onto what is below it (ISO 32000-2, 11.3.5; CSS Compositing and Blending Level 1) */
typedef enum {
	SXBlendNormal,
	SXBlendMultiply,
	SXBlendScreen,
	SXBlendOverlay,
	SXBlendDarken,
	SXBlendLighten,
	SXBlendColorDodge,
	SXBlendColorBurn,
	SXBlendHardLight,
	SXBlendSoftLight,
	SXBlendDifference,
	SXBlendExclusion,
	/* the non-separable modes: computed on the color as a whole */
	SXBlendHue,
	SXBlendSaturation,
	SXBlendColor,
	SXBlendLuminosity
} SXBlendMode;

/*
 * An image the context draws: the bytes of an encoded picture (any format
 * the drawing device reads: PNG, JPEG, SVG...), or pixels (RGBA, 8 bits a
 * channel, not premultiplied, rows top down). It is drawn into the unit
 * square of its space, at whatever size that comes to on the device: a
 * raster device decodes the bytes and renders a vector picture at that
 * size, another may keep the bytes as they are. What a device decodes it
 * keeps here (decoded, freed with the image) to draw the image again; a
 * device that finds another's there frees it and decodes its own.
 */
typedef struct SXImage {
	const unsigned char *bytes;	/* encoded, the caller's; NULL: pixels */
	size_t size;
	unsigned char *rgba;		/* pixels, the image's (SXSetImagePixels) */
	int width, height;
	const void *decoder;		/* which device decoded it (its own key), NULL none */
	void *decoded;
	void (*freeDecoded)(void *decoded);
} SXImage;

/* an image of encoded bytes, which stay the caller's and must outlive it */
void SXInitImage(SXImage *image, const unsigned char *bytes, size_t size);
/* an image of width x height pixels, transparent: 0 when that is too many to hold */
int SXSetImagePixels(SXImage *image, int width, int height);
/* what the image holds freed (its pixels, what a device decoded): the bytes are left alone */
void SXClearImage(SXImage *image);

typedef enum {
	SXPaintSolid,
	SXPaintGradient,
	SXPaintPattern		/* a tile repeated over the plane: an image, or a gradient cut to the tile */
} SXPaintKind;

typedef struct {
	SXPaintKind kind;
	SXColor color;			/* solid */
	const SXGradient *gradient;	/* in its own space; a pattern's when it has no image */
	SXImage *tile;		/* pattern: one tile, in the unit square of its space */
	SXMatrix gradientToTile;	/* pattern of a gradient: its space to the tile's, repeated past its unit square */
	SXMatrix paintToPage;		/* the gradient's or the tile's space to the page */
	double alpha;			/* the constant opacity, 0 to 1 (PDF's ca and CA) */
	SXBlendMode blend;
} SXPaint;

/* a solid paint of an opaque color, drawn normally */
SXPaint SXSolidPaint(double r, double g, double b);

typedef struct {
	/* the path, in its user space mapped to the page by ctm, filled */
	void (*fillPath)(SXDevice *device, const SXPath *path, SXMatrix ctm, SXFillRule rule,
			 const SXPaint *paint);
	/* the path stroked; the style's lengths are in user space, the pen shaped by ctm as PDF's is */
	void (*strokePath)(SXDevice *device, const SXPath *path, SXMatrix ctm, const SXStrokeStyle *style,
			   const SXPaint *paint);
	/*
	 * image drawn into the unit square mapped onto the page by
	 * placement: (0, 0) is the image's top left corner, (1, 1) its
	 * bottom right one, as PDF places images.
	 */
	void (*drawImage)(SXDevice *device, SXImage *image, SXMatrix placement, double alpha,
			  SXBlendMode blend);
	/* what is drawn next is clipped to the path too, until the matching popClip */
	void (*pushClip)(SXDevice *device, const SXPath *path, SXMatrix ctm, SXFillRule rule);
	void (*popClip)(SXDevice *device);
	/* what is drawn next goes into a group, then onto the page as one, with alpha and blend (an isolated group) */
	void (*beginGroup)(SXDevice *device, double alpha, SXBlendMode blend);
	void (*endGroup)(SXDevice *device);
	/*
	 * a glyph filled: its outline (SXFontGlyph: ems, y up) mapped to
	 * the page by glyphToPage, which holds the font size and the flip to
	 * y down; text is what the glyph stands for, UTF-8, NULL when unknown
	 * (kept by the devices that keep text). Stroked or clipping text
	 * goes through strokePath and pushClip with the glyph's outline.
	 */
	void (*fillGlyph)(SXDevice *device, SXFont *font, unsigned glyph, SXMatrix glyphToPage,
			  const SXPaint *paint, const char *text);
	/* a link: its area on the page and where it leads (the strings are copied by the device that keeps them) */
	void (*addLink)(SXDevice *device, const SXLink *link);
	/* the innermost group open filtered, step by step, before it goes onto the page; the steps' lengths in the user
	 * space ctm maps to the page */
	void (*filterGroup)(SXDevice *device, const SXFilter *steps, int count, SXMatrix ctm);
} SXDeviceOps;

struct SXDevice {
	const SXDeviceOps *ops;
	SXMatrix pageToDevice;
};

/*
 * A device leaves NULL the operations it has no use for (a text device
 * draws no paths). Handlers draw through these, which skip them.
 */
static inline void SXFillPath(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule,
				 const SXPaint *paint)
{
	if (d->ops->fillPath)
		d->ops->fillPath(d, path, ctm, rule, paint);
}

static inline void SXStrokePath(SXDevice *d, const SXPath *path, SXMatrix ctm, const SXStrokeStyle *style,
				   const SXPaint *paint)
{
	if (d->ops->strokePath)
		d->ops->strokePath(d, path, ctm, style, paint);
}

static inline void SXDrawImage(SXDevice *d, SXImage *image, SXMatrix placement, double alpha,
				  SXBlendMode blend)
{
	if (d->ops->drawImage)
		d->ops->drawImage(d, image, placement, alpha, blend);
}

static inline void SXPushClip(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule)
{
	if (d->ops->pushClip)
		d->ops->pushClip(d, path, ctm, rule);
}

static inline void SXPopClip(SXDevice *d)
{
	if (d->ops->popClip)
		d->ops->popClip(d);
}

static inline void SXBeginGroup(SXDevice *d, double alpha, SXBlendMode blend)
{
	if (d->ops->beginGroup)
		d->ops->beginGroup(d, alpha, blend);
}

static inline void SXEndGroup(SXDevice *d)
{
	if (d->ops->endGroup)
		d->ops->endGroup(d);
}

static inline void SXFilterGroup(SXDevice *d, const SXFilter *steps, int count, SXMatrix ctm)
{
	if (d->ops->filterGroup)
		d->ops->filterGroup(d, steps, count, ctm);
}

static inline void SXFillGlyph(SXDevice *d, SXFont *font, unsigned glyph, SXMatrix glyphToPage,
				  const SXPaint *paint, const char *text)
{
	if (d->ops->fillGlyph)
		d->ops->fillGlyph(d, font, glyph, glyphToPage, paint, text);
}

static inline void SXAddLink(SXDevice *d, const SXLink *link)
{
	if (d->ops->addLink)
		d->ops->addLink(d, link);
}

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
