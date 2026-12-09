/*
 * graphicsP.h -- the graphics context: what draws a page, wherever it goes
 *
 * The device every drawing goes through: the layout of the web engine
 * paints its boxes with it, and the formats of the document engine draw
 * their pages with it. Its operations are those of the PDF imaging model
 * (ISO 32000-2, chapters 8 and 11), which also hold SVG, XPS, PostScript
 * and CSS: paths filled or stroked with a paint, images, clips,
 * transparency groups, glyphs, and the links of a page.
 *
 * This header knows nothing of documents (WDocument.h): the document
 * model is built on it, never the other way round. It is the start of
 * the graphics layer of the web engine (Sextant), in its own vocabulary
 * (matrices, paths, strokes, colors, gradients, images, fonts asked
 * through an interface); it includes nothing of libwings. The fonts read
 * from font files (docfontP.h) and the raster device, which turns all of
 * it into pixels (rasterdeviceP.h), are libwings' and apart.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_GRAPHICSP_H
#define WINGS_GRAPHICSP_H

#include <stddef.h>

/* ------------------------------------------------------------------ */
/* The vocabulary: geometry, paths, strokes, colors, gradients        */
/* (graphics.c)                                                       */
/* ------------------------------------------------------------------ */

/*
 * What the context says, in its own words: whoever draws turns them into
 * its own (the raster device into libwings' rasterizer, rasterdeviceP.h).
 * Only what is described lives here: no path is flattened, filled or
 * stroked, no gradient sampled.
 */

/* an affine map, as PDF and SVG write it: x' = a x + c y + e, y' = b x + d y + f */
typedef struct {
	double a, b, c, d, e, f;
} SX_Matrix;

extern const SX_Matrix SX_IdentityMatrix;

/* m after n: a point through n, then through m */
SX_Matrix SX_MatrixMultiply(SX_Matrix m, SX_Matrix n);
/* the inverse in *inverse; 0 when m flattens the plane and has none */
int SX_MatrixInverse(SX_Matrix m, SX_Matrix *inverse);
void SX_MatrixApply(SX_Matrix m, double x, double y, double *outX, double *outY);

typedef enum {
	SX_VerbMove,		/* x, y */
	SX_VerbLine,		/* x, y */
	SX_VerbCubic,		/* x1, y1, x2, y2, x3, y3: a cubic Bézier curve */
	SX_VerbClose		/* back to where the subpath began */
} SX_PathVerb;

/* a path as it was said: its verbs and their points, in user space */
typedef struct {
	unsigned char *verbs;	/* SX_PathVerb */
	int verbCount, verbCapacity;
	double *coordinates;	/* each verb's, in order */
	int coordinateCount, coordinateCapacity;
	double x, y;		/* the current point */
	double startX, startY;	/* where the current subpath began */
} SX_Path;

void SX_InitPath(SX_Path *path);
void SX_FreePath(SX_Path *path);
void SX_PathMoveTo(SX_Path *path, double x, double y);
/* a line or curve with no subpath begun begins one at the current point */
void SX_PathLineTo(SX_Path *path, double x, double y);
void SX_PathCubicTo(SX_Path *path, double x1, double y1, double x2, double y2, double x3, double y3);
/* the subpath closed; nothing on an empty path */
void SX_PathClose(SX_Path *path);
/* a closed rectangle, clockwise from (x, y) in a y-down space */
void SX_PathRectangle(SX_Path *path, double x, double y, double width, double height);

typedef enum {
	SX_FillNonZero,
	SX_FillEvenOdd
} SX_FillRule;

typedef enum {
	SX_CapButt,
	SX_CapRound,
	SX_CapSquare
} SX_LineCap;

typedef enum {
	SX_JoinMiter,
	SX_JoinRound,
	SX_JoinBevel
} SX_LineJoin;

/* how a path is stroked, its lengths in user space (ISO 32000-2, 8.4.3) */
typedef struct {
	double width;		/* 0: the thinnest line the device draws */
	SX_LineCap cap;
	SX_LineJoin join;
	double miterLimit;	/* the longest miter, as a multiple of the width */
	const double *dash;	/* on and off lengths; NULL or all zero: solid */
	int dashCount;
	double dashOffset;
} SX_StrokeStyle;

typedef struct {
	float r, g, b, a;	/* sRGB, 0 to 1, alpha not premultiplied */
} SX_Color;

typedef enum {
	SX_SpreadPad,		/* the end colors go on */
	SX_SpreadReflect,	/* the gradient goes back and forth */
	SX_SpreadRepeat		/* the gradient starts again */
} SX_GradientSpread;

#define SX_GRADIENT_STOPS_MAX 64

typedef struct {
	double offset;		/* 0 to 1, never below the previous stop's */
	SX_Color color;
} SX_GradientStop;

/* a gradient in its own space: along a line, or from a focal point out to a circle */
typedef struct {
	int radial;
	double x1, y1, x2, y2;		/* linear: from (x1, y1) to (x2, y2) */
	double cx, cy, r, fx, fy;	/* radial: the end circle and the focal point */
	SX_GradientSpread spread;
	SX_GradientStop stops[SX_GRADIENT_STOPS_MAX];
	int stopCount;			/* at least one */
} SX_Gradient;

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
} SX_FontMetrics;

typedef struct SX_Font SX_Font;

typedef struct {
	/* the glyph of a Unicode character, 0 when the font has none */
	unsigned (*glyphIndex)(SX_Font *font, unsigned codepoint);
	/*
	 * The outline of a glyph in ems (one unit an em, y up, the pen at
	 * the origin on the baseline) and its advance in ems; NULL when the
	 * font has no such glyph. Valid while the font lives.
	 */
	const SX_Path *(*glyph)(SX_Font *font, unsigned glyph, double *advance);
	void (*metrics)(SX_Font *font, SX_FontMetrics *metrics);
} SX_FontOps;

/*
 * A font: whoever makes it (a platform for the installed fonts, a
 * document format for the ones it embeds) fills in its operations and
 * keeps it alive while anything draws with it. The context only asks.
 */
struct SX_Font {
	const SX_FontOps *ops;
};

static inline unsigned SX_FontGlyphIndex(SX_Font *font, unsigned codepoint)
{
	return font->ops->glyphIndex(font, codepoint);
}

static inline const SX_Path *SX_FontGlyph(SX_Font *font, unsigned glyph, double *advance)
{
	return font->ops->glyph(font, glyph, advance);
}

static inline void SX_GetFontMetrics(SX_Font *font, SX_FontMetrics *metrics)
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

typedef struct W_DocDevice W_DocDevice;

/* a link of a page: where it is clicked and where it leads */
typedef struct {
	double x0, y0, x1, y1;	/* its area, page points from the top left corner, y down */
	const char *uri;	/* a web address, a mail address, a file; NULL: a place of the same document */
	int page;		/* uri NULL: the page of that place (0 the first) */
	double x, y;		/* and its point, page points; negative: the page's top left */
} W_DocLink;

/* how a color goes onto what is below it (ISO 32000-2, 11.3.5; CSS Compositing and Blending Level 1) */
typedef enum {
	W_BlendNormal,
	W_BlendMultiply,
	W_BlendScreen,
	W_BlendOverlay,
	W_BlendDarken,
	W_BlendLighten,
	W_BlendColorDodge,
	W_BlendColorBurn,
	W_BlendHardLight,
	W_BlendSoftLight,
	W_BlendDifference,
	W_BlendExclusion,
	/* the non-separable modes: computed on the color as a whole */
	W_BlendHue,
	W_BlendSaturation,
	W_BlendColor,
	W_BlendLuminosity
} W_BlendMode;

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
typedef struct W_GraphicsImage {
	const unsigned char *bytes;	/* encoded, the caller's; NULL: pixels */
	size_t size;
	unsigned char *rgba;		/* pixels, the image's (W_SetImagePixels) */
	int width, height;
	const void *decoder;		/* which device decoded it (its own key), NULL none */
	void *decoded;
	void (*freeDecoded)(void *decoded);
} W_GraphicsImage;

/* an image of encoded bytes, which stay the caller's and must outlive it */
void W_InitGraphicsImage(W_GraphicsImage *image, const unsigned char *bytes, size_t size);
/* an image of width x height pixels, transparent: 0 when that is too many to hold */
int W_SetImagePixels(W_GraphicsImage *image, int width, int height);
/* what the image holds freed (its pixels, what a device decoded): the bytes are left alone */
void W_ClearGraphicsImage(W_GraphicsImage *image);

typedef enum {
	W_PaintSolid,
	W_PaintGradient,
	W_PaintPattern		/* a tile repeated over the plane: an image, or a gradient cut to the tile */
} W_PaintKind;

typedef struct {
	W_PaintKind kind;
	SX_Color color;			/* solid */
	const SX_Gradient *gradient;	/* in its own space; a pattern's when it has no image */
	W_GraphicsImage *tile;		/* pattern: one tile, in the unit square of its space */
	SX_Matrix gradientToTile;	/* pattern of a gradient: its space to the tile's, repeated past its unit square */
	SX_Matrix paintToPage;		/* the gradient's or the tile's space to the page */
	double alpha;			/* the constant opacity, 0 to 1 (PDF's ca and CA) */
	W_BlendMode blend;
} W_DocPaint;

/* a solid paint of an opaque color, drawn normally */
W_DocPaint W_DocSolidPaint(double r, double g, double b);

typedef struct {
	/* the path, in its user space mapped to the page by ctm, filled */
	void (*fillPath)(W_DocDevice *device, const SX_Path *path, SX_Matrix ctm, SX_FillRule rule,
			 const W_DocPaint *paint);
	/* the path stroked; the style's lengths are in user space, the pen shaped by ctm as PDF's is */
	void (*strokePath)(W_DocDevice *device, const SX_Path *path, SX_Matrix ctm, const SX_StrokeStyle *style,
			   const W_DocPaint *paint);
	/*
	 * image drawn into the unit square mapped onto the page by
	 * placement: (0, 0) is the image's top left corner, (1, 1) its
	 * bottom right one, as PDF places images.
	 */
	void (*drawImage)(W_DocDevice *device, W_GraphicsImage *image, SX_Matrix placement, double alpha,
			  W_BlendMode blend);
	/* what is drawn next is clipped to the path too, until the matching popClip */
	void (*pushClip)(W_DocDevice *device, const SX_Path *path, SX_Matrix ctm, SX_FillRule rule);
	void (*popClip)(W_DocDevice *device);
	/* what is drawn next goes into a group, then onto the page as one, with alpha and blend (an isolated group) */
	void (*beginGroup)(W_DocDevice *device, double alpha, W_BlendMode blend);
	void (*endGroup)(W_DocDevice *device);
	/*
	 * a glyph filled: its outline (SX_FontGlyph: ems, y up) mapped to
	 * the page by glyphToPage, which holds the font size and the flip to
	 * y down; text is what the glyph stands for, UTF-8, NULL when unknown
	 * (kept by the devices that keep text). Stroked or clipping text
	 * goes through strokePath and pushClip with the glyph's outline.
	 */
	void (*fillGlyph)(W_DocDevice *device, SX_Font *font, unsigned glyph, SX_Matrix glyphToPage,
			  const W_DocPaint *paint, const char *text);
	/* a link: its area on the page and where it leads (the strings are copied by the device that keeps them) */
	void (*addLink)(W_DocDevice *device, const W_DocLink *link);
} W_DocDeviceOps;

struct W_DocDevice {
	const W_DocDeviceOps *ops;
	SX_Matrix pageToDevice;
};

/*
 * A device leaves NULL the operations it has no use for (a text device
 * draws no paths). Handlers draw through these, which skip them.
 */
static inline void W_DocFillPath(W_DocDevice *d, const SX_Path *path, SX_Matrix ctm, SX_FillRule rule,
				 const W_DocPaint *paint)
{
	if (d->ops->fillPath)
		d->ops->fillPath(d, path, ctm, rule, paint);
}

static inline void W_DocStrokePath(W_DocDevice *d, const SX_Path *path, SX_Matrix ctm, const SX_StrokeStyle *style,
				   const W_DocPaint *paint)
{
	if (d->ops->strokePath)
		d->ops->strokePath(d, path, ctm, style, paint);
}

static inline void W_DocDrawImage(W_DocDevice *d, W_GraphicsImage *image, SX_Matrix placement, double alpha,
				  W_BlendMode blend)
{
	if (d->ops->drawImage)
		d->ops->drawImage(d, image, placement, alpha, blend);
}

static inline void W_DocPushClip(W_DocDevice *d, const SX_Path *path, SX_Matrix ctm, SX_FillRule rule)
{
	if (d->ops->pushClip)
		d->ops->pushClip(d, path, ctm, rule);
}

static inline void W_DocPopClip(W_DocDevice *d)
{
	if (d->ops->popClip)
		d->ops->popClip(d);
}

static inline void W_DocBeginGroup(W_DocDevice *d, double alpha, W_BlendMode blend)
{
	if (d->ops->beginGroup)
		d->ops->beginGroup(d, alpha, blend);
}

static inline void W_DocEndGroup(W_DocDevice *d)
{
	if (d->ops->endGroup)
		d->ops->endGroup(d);
}

static inline void W_DocFillGlyph(W_DocDevice *d, SX_Font *font, unsigned glyph, SX_Matrix glyphToPage,
				  const W_DocPaint *paint, const char *text)
{
	if (d->ops->fillGlyph)
		d->ops->fillGlyph(d, font, glyph, glyphToPage, paint, text);
}

static inline void W_DocAddLink(W_DocDevice *d, const W_DocLink *link)
{
	if (d->ops->addLink)
		d->ops->addLink(d, link);
}

#endif
