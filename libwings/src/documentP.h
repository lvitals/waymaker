/*
 * documentP.h -- the inside of the document engine: format handlers and devices
 *
 * A format is a handler: a struct WMDocumentFormat that describes it and
 * holds its operations. document.c keeps the table of handlers, tells a
 * file's format, checks every argument and the format's capabilities, and
 * calls the handler only with what is valid (a page in range, a field the
 * format keeps). A handler never sees a WMDocument it does not own,
 * except the source given to its writer, which it reads through the
 * public API (WDocument.h) like any program.
 *
 * Drawing: a handler draws a page through a W_DocDevice, whatever the
 * device makes of it (pixels, text, a file of another format).
 *
 * To add a format, see docs/libwings/pt-BR/13-documentos.md, "Um formato
 * novo": a file src/doc<format>.c that defines its handler, its name in
 * the table of document.c, its tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_DOCUMENTP_H
#define WINGS_DOCUMENTP_H

#include <WINGs/WArchive.h>
#include <WINGs/WDocument.h>

#include "otfont.h"
#include "pathP.h"

/* ------------------------------------------------------------------ */
/* Telling the format                                                 */
/* ------------------------------------------------------------------ */

/* how sure a handler is that a file is its own; the highest wins, the file name breaks ties */
typedef enum {
	W_DocNoMatch,
	W_DocMatchName,		/* only the extension says so */
	W_DocMatchContainer,	/* a generic container holding the right things (a ZIP of pictures) */
	W_DocMatchSignature	/* a signature of its own (%PDF-, an EPUB's mimetype) */
} W_DocMatch;

/* the bytes at the start of a file every probe sees */
#define W_DOC_PROBE_HEAD 4096

/* a file being told: what a probe and an open may look at */
typedef struct {
	const char *path;
	const unsigned char *head;	/* the first headSize bytes */
	size_t headSize;
	/* the file opened as an archive: once, when first asked, for every probe */
	WMArchive *archive;
	int archiveTried;
} W_DocProbe;

/* the file as an archive (owned by the probe), NULL when it is not one */
WMArchive *W_DocProbeArchive(W_DocProbe *probe);
/* the archive handed over to the caller (an open that keeps it); NULL when it is not one */
WMArchive *W_DocProbeTakeArchive(W_DocProbe *probe);
/* the file name ends with one of the format's extensions */
int W_DocProbeHasExtension(const W_DocProbe *probe, const WMDocumentFormat *format);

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
 * A handler draws a page through a device, without knowing where the
 * page goes: pixels (the raster device), and later text, links, PDF or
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

typedef enum {
	W_PaintSolid,
	W_PaintGradient,
	W_PaintPattern		/* an image tile repeated over the plane */
} W_PaintKind;

typedef struct {
	W_PaintKind kind;
	W_Color color;			/* solid */
	const W_Gradient *gradient;	/* in its own space */
	RImage *tile;			/* pattern: one tile, its pixels its space */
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
	void (*drawImage)(W_DocDevice *device, RImage *image, W_Matrix placement, double alpha, W_BlendMode blend);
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
	void (*addLink)(W_DocDevice *device, const WMDocumentLink *link);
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

static inline void W_DocDrawImage(W_DocDevice *d, RImage *image, W_Matrix placement, double alpha, W_BlendMode blend)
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

static inline void W_DocAddLink(W_DocDevice *d, const WMDocumentLink *link)
{
	if (d->ops->addLink)
		d->ops->addLink(d, link);
}

/* the page drawn through device (after the page number is checked) */
WMDocumentStatus W_DocRenderPageTo(WMDocument *doc, int page, W_DocDevice *device);

/* ------------------------------------------------------------------ */
/* The text and box devices (doctext.c, doclinks.c)                   */
/* ------------------------------------------------------------------ */

/* a device that keeps the text of the glyphs drawn through it; NULL out of memory */
W_DocDevice *W_NewTextDevice(void);
/* the text it kept, in reading order; the device freed. NULL and *status when memory ran out */
WMDocumentText *W_FinishTextDevice(W_DocDevice *device, WMDocumentStatus *status);
/* a device that keeps the links given to it */
W_DocDevice *W_NewBoxDevice(void);
WMDocumentLinks *W_FinishBoxDevice(W_DocDevice *device, WMDocumentStatus *status);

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

/* ------------------------------------------------------------------ */
/* Handlers                                                           */
/* ------------------------------------------------------------------ */

/* a page that is one picture: its encoded bytes (the handler's, valid until the document changes) */
typedef struct {
	const unsigned char *data;
	size_t size;
	const char *format;	/* as RGetImageDataFormat says: "PNG", "JPEG"... */
} W_PageImage;

#define W_DOC_FIELD_BIT(field) (1u << (field))

struct WMDocumentFormat {
	const char *name;
	const char *description;	/* marked N_(), translated when given out */
	const char *mimeType;
	const char *const *extensions;
	unsigned capabilities;
	unsigned fields;	/* W_DOC_FIELD_BIT of each field it keeps */

	/* how sure it is the file is its own */
	W_DocMatch (*probe)(W_DocProbe *probe);
	/* the document's state made from the file */
	WMDocumentStatus (*open)(W_DocProbe *probe, void **state);
	/* a new, empty document (WMDocumentCanWrite) */
	WMDocumentStatus (*create)(void **state);
	void (*close)(void *state);

	int (*pageCount)(void *state);
	WMDocumentStatus (*pageSize)(void *state, int page, WMDocumentSize *size);
	WMDocumentStatus (*renderPage)(void *state, int page, W_DocDevice *device);
	/* the picture a page is, when it is one (may be NULL: no page is) */
	int (*pageImage)(void *state, int page, W_PageImage *image);

	/*
	 * WMDocumentCanEditPages; at and from/to already checked. A page
	 * taken out is the handler's own (everything it is: picture, its
	 * metadata, its rotation), kept by the history of edits to be put
	 * back by undo or redo, freed when it no longer can be.
	 */
	WMDocumentStatus (*insertImage)(void *state, int at, const W_PageImage *image);
	void *(*takePage)(void *state, int page);	/* NULL: out of memory */
	WMDocumentStatus (*putPage)(void *state, int at, void *page);
	void (*freePage)(void *page);
	WMDocumentStatus (*movePage)(void *state, int from, int to);
	/* turned quarterTurns (1 to 3) quarters clockwise; may be NULL: pages are not turned */
	WMDocumentStatus (*rotatePage)(void *state, int page, int quarterTurns);

	const char *(*metadata)(void *state, WMDocumentField field);
	/* WMDocumentCanEditMetadata; value NULL removes the field */
	WMDocumentStatus (*setMetadata)(void *state, WMDocumentField field, const char *value);

	/* source, of any format, written to path in this one (WMDocumentCanWrite) */
	WMDocumentStatus (*write)(WMDocument *source, const char *path, const WMDocumentSaveOptions *options);

	/* the outline (may be NULL: the format has none); index already checked, the title the handler's */
	int (*outlineCount)(void *state);
	void (*outlineItem)(void *state, int index, WMDocumentOutlineItem *item);
};

/* the handlers (document.c lists them) */
extern const WMDocumentFormat W_ComicZipFormat, W_ComicTarFormat, W_Comic7zFormat;

/* for a writer: the state of a source of its own format, NULL for another format */
void *W_DocumentState(WMDocument *doc, const WMDocumentFormat *format);
/* for a writer: the picture a page of any document is, when it is one */
int W_DocumentPageImage(WMDocument *doc, int page, W_PageImage *image);
/* the status of an archive operation as a document's */
WMDocumentStatus W_DocStatusOfArchive(WMArchiveStatus status);

#endif
