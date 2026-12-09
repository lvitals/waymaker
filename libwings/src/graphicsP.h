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
 * the graphics layer of the web engine (Sextant); the geometry and the
 * font files are libwings', through WPath.h and WFontFile.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_GRAPHICSP_H
#define WINGS_GRAPHICSP_H

#include <wraster.h>
#include <WINGs/WFontFile.h>
#include <WINGs/WPath.h>

/* ------------------------------------------------------------------ */
/* Fonts (docfont.c)                                                  */
/* ------------------------------------------------------------------ */

/* a font a document draws with: a font file and the outlines of its glyphs, made as they are asked for */
typedef struct W_DocFont W_DocFont;

/* a font from bytes a document embeds (W_OpenFontData); NULL when they are no font this reads */
W_DocFont *W_DocOpenFont(const unsigned char *data, size_t size, int faceIndex);
/* an installed font, standing in for one a document names without embedding */
W_DocFont *W_DocOpenFontFile(const char *path, int faceIndex);
/* a font file opened by someone else (an installed font the font database keeps): not closed with the font */
W_DocFont *W_DocUseFontFile(W_FontFile *file);
void W_DocCloseFont(W_DocFont *font);
/* its file, for what maps a document's codes to glyphs (cmaps, names, CIDs) */
W_FontFile *W_DocFontFile(W_DocFont *font);
/* how far the font reaches above the baseline and below it (negative), in ems */
void W_DocFontMetrics(W_DocFont *font, double *ascent, double *descent);
/*
 * The outline of a glyph in ems (one unit an em, y up, the pen at the
 * origin on the baseline) and its advance in ems; NULL when the font has
 * no such glyph or memory ran out. Valid while the font is open.
 */
const W_Path *W_DocFontGlyph(W_DocFont *font, unsigned glyph, double *advance);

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
	W_Color color;			/* solid */
	const W_Gradient *gradient;	/* in its own space; a pattern's when it has no image */
	W_GraphicsImage *tile;		/* pattern: one tile, in the unit square of its space */
	W_Matrix gradientToTile;	/* pattern of a gradient: its space to the tile's, repeated past its unit square */
	W_Matrix paintToPage;		/* the gradient's or the tile's space to the page */
	double alpha;			/* the constant opacity, 0 to 1 (PDF's ca and CA) */
	W_BlendMode blend;
} W_DocPaint;

/* a solid paint of an opaque color, drawn normally */
W_DocPaint W_DocSolidPaint(double r, double g, double b);

typedef struct {
	/* the path, in its user space mapped to the page by ctm, filled */
	void (*fillPath)(W_DocDevice *device, const W_Path *path, W_Matrix ctm, W_FillRule rule,
			 const W_DocPaint *paint);
	/* the path stroked; the style's lengths are in user space, the pen shaped by ctm as PDF's is */
	void (*strokePath)(W_DocDevice *device, const W_Path *path, W_Matrix ctm, const W_StrokeStyle *style,
			   const W_DocPaint *paint);
	/*
	 * image drawn into the unit square mapped onto the page by
	 * placement: (0, 0) is the image's top left corner, (1, 1) its
	 * bottom right one, as PDF places images.
	 */
	void (*drawImage)(W_DocDevice *device, W_GraphicsImage *image, W_Matrix placement, double alpha,
			  W_BlendMode blend);
	/* what is drawn next is clipped to the path too, until the matching popClip */
	void (*pushClip)(W_DocDevice *device, const W_Path *path, W_Matrix ctm, W_FillRule rule);
	void (*popClip)(W_DocDevice *device);
	/* what is drawn next goes into a group, then onto the page as one, with alpha and blend (an isolated group) */
	void (*beginGroup)(W_DocDevice *device, double alpha, W_BlendMode blend);
	void (*endGroup)(W_DocDevice *device);
	/*
	 * a glyph filled: its outline (W_DocFontGlyph: ems, y up) mapped to
	 * the page by glyphToPage, which holds the font size and the flip to
	 * y down; text is what the glyph stands for, UTF-8, NULL when unknown
	 * (kept by the devices that keep text). Stroked or clipping text
	 * goes through strokePath and pushClip with the glyph's outline.
	 */
	void (*fillGlyph)(W_DocDevice *device, W_DocFont *font, unsigned glyph, W_Matrix glyphToPage,
			  const W_DocPaint *paint, const char *text);
	/* a link: its area on the page and where it leads (the strings are copied by the device that keeps them) */
	void (*addLink)(W_DocDevice *device, const W_DocLink *link);
} W_DocDeviceOps;

struct W_DocDevice {
	const W_DocDeviceOps *ops;
	W_Matrix pageToDevice;
};

/*
 * A device leaves NULL the operations it has no use for (a text device
 * draws no paths). Handlers draw through these, which skip them.
 */
static inline void W_DocFillPath(W_DocDevice *d, const W_Path *path, W_Matrix ctm, W_FillRule rule,
				 const W_DocPaint *paint)
{
	if (d->ops->fillPath)
		d->ops->fillPath(d, path, ctm, rule, paint);
}

static inline void W_DocStrokePath(W_DocDevice *d, const W_Path *path, W_Matrix ctm, const W_StrokeStyle *style,
				   const W_DocPaint *paint)
{
	if (d->ops->strokePath)
		d->ops->strokePath(d, path, ctm, style, paint);
}

static inline void W_DocDrawImage(W_DocDevice *d, W_GraphicsImage *image, W_Matrix placement, double alpha,
				  W_BlendMode blend)
{
	if (d->ops->drawImage)
		d->ops->drawImage(d, image, placement, alpha, blend);
}

static inline void W_DocPushClip(W_DocDevice *d, const W_Path *path, W_Matrix ctm, W_FillRule rule)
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

static inline void W_DocFillGlyph(W_DocDevice *d, W_DocFont *font, unsigned glyph, W_Matrix glyphToPage,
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

/* ------------------------------------------------------------------ */
/* The raster device                                                  */
/* ------------------------------------------------------------------ */

/* an open transparency group: the layer it is drawn into, then what puts it onto the one below */
typedef struct {
	RImage *layer;		/* RGBA, the target's size, transparent at first */
	int x0, y0, x1, y1;	/* the pixels drawn into it */
	double alpha;
	W_BlendMode blend;
} W_RasterGroup;

/* pixels: the page drawn into an RImage (its fields are docraster.c's) */
typedef struct {
	W_DocDevice device;
	RImage *target;
	W_ClipMask page;	/* the clip of the whole target */
	W_ClipMask *clips;	/* each one inside the one before it */
	int clipCount, clipCapacity;
	W_RasterGroup *groups;
	int groupCount, groupCapacity;
	/* clips and groups that could not be kept for want of memory: nothing is drawn until they close */
	int lostClips, lostGroups;
	int failed;		/* memory ran out: something was not drawn */
} W_RasterDevice;

/* a raster device drawing into target, a page scaled by pixelsPerPoint, its top left at (0, 0); paper white */
void W_InitRasterDevice(W_RasterDevice *raster, RImage *target, double pixelsPerPoint);
/* the open groups and clips closed and freed; 0 when something could not be drawn for want of memory */
int W_FinishRasterDevice(W_RasterDevice *raster);

#endif
