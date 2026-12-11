/*
 * platform.c -- the web engine's platform on libwings' public API (platform.h)
 *
 * What the engines ask of the system, answered by libwings: the fonts of
 * its font database (WINGs/WSystemFonts.h), what URLs point to (fetch.h), the
 * colors of the screen's palette (WMTextColor, WMBaseColor...: as they
 * are when asked, a new theme included), the pictures wraster reads
 * (their sizes and pixels), the fonts a page brings (opened from their
 * bytes by the font file reader; WOFF tables inflated by WCompress.h),
 * the bidi classes of WINGs/WBidi.h. Only translation lives here: the
 * choices are the engines' (which family, which face) or libwings'
 * (which fonts are installed, which colors are on).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "platform.h"
#include "fetch.h"
#include "docfont.h"

#include <WINGs/WBidi.h>
#include <WINGs/WCompress.h>
#include <WINGs/WSystemFonts.h>
#include <WINGs/WUtil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the screen whose palette gives the system colors */
static WMScreen *paletteScreen;

/* the installed faces as fonts of the graphics context: one each, kept as the font database keeps the files */
static struct {
	W_FontFile **files;
	DocFont **fonts;
	int count, capacity;
} faces;

static SXFont *faceFont(W_FontFile *file)
{
	if (file == NULL)
		return NULL;
	for (int i = 0; i < faces.count; i++)
		if (faces.files[i] == file)
			return DocFontHandle(faces.fonts[i]);
	if (faces.count == faces.capacity) {
		faces.capacity = faces.capacity ? faces.capacity * 2 : 16;
		faces.files = wrealloc(faces.files, sizeof(W_FontFile *) * (size_t)faces.capacity);
		faces.fonts = wrealloc(faces.fonts, sizeof(DocFont *) * (size_t)faces.capacity);
	}
	faces.fonts[faces.count] = DocUseFontFile(file);
	if (faces.fonts[faces.count] == NULL)
		return NULL;
	faces.files[faces.count] = file;
	return DocFontHandle(faces.fonts[faces.count++]);
}

static SXFont *findFont(void *data, const char *family, int style, int *mono)
{
	Bool isMono = False;
	int flags = ((style & SXFontBold) ? W_FONT_BOLD : 0) | ((style & SXFontItalic) ? W_FONT_ITALIC : 0);
	W_FontFile *file = W_FindSystemFont(family, flags, NULL, &isMono);

	(void)data;
	*mono = isMono;
	return faceFont(file);
}

static SXFont *fallbackFont(void *data, unsigned codepoint, int mono, unsigned *glyph)
{
	(void)data;
	return faceFont(W_FallbackFont(codepoint, mono ? True : False, glyph));
}

static const char *genericFamily(void *data, int mono)
{
	(void)data;
	return W_SystemFamilyForGeneric(mono ? True : False);
}

/* the bytes of a URL: files and HTTP (fetch.h) */
static unsigned char *load(void *data, const char *url, size_t *size)
{
	(void)data;
	return FetchURL(url, size, NULL, NULL);
}

/*
 * The system colors of CSS Color 4 (6.2) in the palette's terms: the
 * canvas and fields the base of text fields and lists, buttons the face
 * of bordered buttons with the text on it and their dark edge, disabled
 * text the dimmed text, highlights and selected items the chosen rows,
 * links and the accent the accent.
 */
static int systemColor(void *data, SXSystemColor which, double rgba[4])
{
	WMScreen *scr = paletteScreen;
	WMColor *c;

	(void)data;
	if (scr == NULL)
		return 0;
	switch (which) {
	case SXSystemCanvas:
	case SXSystemField:
		c = WMBaseColor(scr);
		break;
	case SXSystemCanvasText:
	case SXSystemFieldText:
	case SXSystemButtonText:
		c = WMTextColor(scr);
		break;
	case SXSystemButtonFace:
		c = WMGrayColor(scr);
		break;
	case SXSystemButtonBorder:
		c = WMDarkGrayColor(scr);
		break;
	case SXSystemGrayText:
		c = WMDisabledTextColor(scr);
		break;
	case SXSystemHighlight:
	case SXSystemSelectedItem:
	case SXSystemMark:
		c = WMSelectedColor(scr);
		break;
	case SXSystemHighlightText:
	case SXSystemSelectedItemText:
	case SXSystemMarkText:
	case SXSystemAccentColorText:
		c = WMSelectedTextColor(scr);
		break;
	case SXSystemAccentColor:
	case SXSystemLinkText:
	case SXSystemVisitedText:
	case SXSystemActiveText:
		c = WMAccentColor(scr);
		break;
	default:
		return 0;
	}
	rgba[0] = WMRedComponentOfColor(c) / 65535.0;
	rgba[1] = WMGreenComponentOfColor(c) / 65535.0;
	rgba[2] = WMBlueComponentOfColor(c) / 65535.0;
	rgba[3] = 1;
	WMReleaseColor(c);
	return 1;
}

/* the formats wraster decodes: an SVG's size from its root, the others' in pixels from their header */
static int imageSize(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
		     double *ratio)
{
	const char *format = RGetImageDataFormat(bytes, size);
	int w, h;

	(void)data;
	if (format == NULL)
		return 0;
	if (strcmp(format, "SVG") == 0)
		return RGetSVGDataSize((const char *)bytes, size, width, height, ratio);
	if (!RGetImageDataSize(bytes, size, &w, &h) || w <= 0 || h <= 0)
		return 0;
	*width = w;
	*height = h;
	*ratio = (double)w / h;
	return 1;
}

/* the Bidi_Class of WBidi.h (the Unicode Character Database), name by name */
static SXBidiClass bidiClass(void *data, unsigned codepoint)
{
	(void)data;
	switch (W_BidiClassOf(codepoint)) {
	case W_BIDI_L: return SXBidiL;
	case W_BIDI_R: return SXBidiR;
	case W_BIDI_AL: return SXBidiAL;
	case W_BIDI_EN: return SXBidiEN;
	case W_BIDI_ES: return SXBidiES;
	case W_BIDI_ET: return SXBidiET;
	case W_BIDI_AN: return SXBidiAN;
	case W_BIDI_CS: return SXBidiCS;
	case W_BIDI_NSM: return SXBidiNSM;
	case W_BIDI_BN: return SXBidiBN;
	case W_BIDI_B: return SXBidiB;
	case W_BIDI_S: return SXBidiS;
	case W_BIDI_WS: return SXBidiWS;
	case W_BIDI_LRE: return SXBidiLRE;
	case W_BIDI_LRO: return SXBidiLRO;
	case W_BIDI_RLE: return SXBidiRLE;
	case W_BIDI_RLO: return SXBidiRLO;
	case W_BIDI_PDF: return SXBidiPDF;
	case W_BIDI_LRI: return SXBidiLRI;
	case W_BIDI_RLI: return SXBidiRLI;
	case W_BIDI_FSI: return SXBidiFSI;
	case W_BIDI_PDI: return SXBidiPDI;
	case W_BIDI_ON: break;
	}
	return SXBidiON;
}

/* the pictures wraster decodes; an SVG drawn at the size asked for */
static unsigned char *decodeImage(void *data, const unsigned char *bytes, size_t size, int width, int height,
				  double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	const char *format = RGetImageDataFormat(bytes, size);
	RImage *image;
	unsigned char *rgba;
	size_t count;
	int w, h;

	(void)data;
	if (format == NULL)
		return NULL;
	*scalable = strcmp(format, "SVG") == 0;
	if (*scalable)
		image = RRenderSVG((const char *)bytes, size, width, height);
	else if (RGetImageDataSize(bytes, size, &w, &h) && (double)w * h > maxPixels)
		return NULL;
	else
		image = RDecodeImageData(bytes, size);
	if (image == NULL)
		return NULL;
	/* the image's own pixels taken (RReleaseImage frees them with free), not copied: RGB widened in place, from
	 * the last pixel back */
	count = (size_t)image->width * (size_t)image->height;
	if (image->format == RRGBAFormat) {
		rgba = image->data;
	} else if ((rgba = realloc(image->data, count * 4)) != NULL) {
		for (size_t i = count; i-- > 0;) {
			rgba[4 * i + 3] = 255;
			rgba[4 * i + 2] = rgba[3 * i + 2];
			rgba[4 * i + 1] = rgba[3 * i + 1];
			rgba[4 * i] = rgba[3 * i];
		}
	} else {
		rgba = NULL;	/* image->data still the image's */
	}
	if (rgba)
		image->data = NULL;
	*outWidth = (int)image->width;
	*outHeight = (int)image->height;
	RReleaseImage(image);
	return rgba;
}

unsigned char *DecodePicture(const unsigned char *bytes, size_t size, double maxPixels, int *width, int *height)
{
	const char *format = RGetImageDataFormat(bytes, size);
	int scalable;

	if (format == NULL || strcmp(format, "SVG") == 0)
		return NULL;
	return decodeImage(NULL, bytes, size, 0, 0, maxPixels, width, height, &scalable);
}

/*
 * A picture's MIME type (RFC 6838: image/<subtype>[+suffix], then
 * parameters) decoded when wraster decodes its subtype from memory, named
 * as RGetImageDataFormat names it ("image/svg+xml": SVG).
 */
static int decodesImageType(void *data, const char *mimeType)
{
	const char *subtype, *end;
	size_t length;

	(void)data;
	if (strncasecmp(mimeType, "image/", 6) != 0)
		return 0;
	subtype = mimeType + 6;
	for (end = subtype; *end && *end != '+' && *end != ';' && *end != ' ' && *end != '\t'; end++)
		;
	length = (size_t)(end - subtype);
	for (char **format = RSupportedDataFormats(); *format; format++)
		if (strlen(*format) == length && strncasecmp(*format, subtype, length) == 0)
			return 1;
	return 0;
}

/* a raw deflate stream decoded (the tables of a WOFF font) */
static unsigned char *inflate(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize,
			      size_t *consumed)
{
	(void)data;
	return WMInflate(bytes, size, maxOut, outSize, consumed);
}

/* the Brotli stream of a WOFF 2.0 font */
static unsigned char *brotliDecode(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize)
{
	(void)data;
	return WMBrotliDecode(bytes, size, maxOut, outSize);
}

/* a document's font from the bytes of its file (W_OpenFontData copies them) */
static SXFont *openFont(void *data, const unsigned char *bytes, size_t size)
{
	DocFont *font = DocOpenFont(bytes, size, 0);

	(void)data;
	return font ? DocFontHandle(font) : NULL;
}

static void closeFont(void *data, SXFont *font)
{
	(void)data;
	DocCloseFont(DocFontOfHandle(font));
}

const SXPlatform *WingsPlatform(WMScreen *scr)
{
	static const SXPlatform platform = {
		.findFont = findFont,
		.fallbackFont = fallbackFont,
		.genericFamily = genericFamily,
		.load = load,
		.systemColor = systemColor,
		.bidiClass = bidiClass,
		.imageSize = imageSize,
		.decodeImage = decodeImage,
		.decodesImageType = decodesImageType,
		.openFont = openFont,
		.inflate = inflate,
		.brotliDecode = brotliDecode,
		.closeFont = closeFont,
	};

	if (paletteScreen == NULL)
		paletteScreen = scr;
	return &platform;
}
