/*
 * platform.c -- Sextant's platform on libwings' public API (platform.h)
 *
 * What the engines ask of the system, answered by libwings: the fonts of
 * its font database (WINGs/WSystemFonts.h), the files of file: URLs, the
 * colors of the screen's palette (WMTextColor, WMBaseColor...: as they
 * are when asked, a new theme included), the pictures wraster reads and
 * writes (their formats, sizes and pixels; a picture turned; pixels
 * encoded as PNG), the bidi classes of WINGs/WBidi.h, deflate and CRC-32
 * (WINGs/WCompress.h; the document engine's archives). Only translation
 * lives here: the choices are the engines' (which family, which face) or
 * libwings' (which fonts are installed, which colors are on).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "platform.h"
#include "docfont.h"

#include <WINGs/WBidi.h>
#include <WINGs/WCompress.h>
#include <WINGs/WSystemFonts.h>
#include <WINGs/WUtil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* the bytes of a file: URL; any other scheme is not this port's to read */
static unsigned char *load(void *data, const char *url, size_t *size)
{
	char *path = wpathfromfileuri(url);
	unsigned char *bytes = NULL;
	FILE *file;
	long length;

	(void)data;
	if (path == NULL)
		return NULL;
	file = fopen(path, "rb");
	wfree(path);
	if (file == NULL)
		return NULL;
	if (fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) >= 0 && fseek(file, 0, SEEK_SET) == 0) {
		/* one byte more: an empty file is no failure */
		bytes = wmalloc((size_t)length + 1);
		if (fread(bytes, 1, (size_t)length, file) != (size_t)length) {
			wfree(bytes);
			bytes = NULL;
		} else {
			*size = (size_t)length;
		}
	}
	fclose(file);
	return bytes;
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

/* ---- compression: libwings' deflate and CRC-32 (WCompress.h) ---- */

static WMCompressLevel compressLevel(SXCompressLevel level)
{
	switch (level) {
	case SXCompressFastest:
		return WMCompressFastest;
	case SXCompressSmallest:
		return WMCompressSmallest;
	case SXCompressDefault:
		break;
	}
	return WMCompressDefault;
}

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

static unsigned char *inflatePrefix(void *data, const void *bytes, size_t size, size_t count, size_t *outSize)
{
	(void)data;
	return WMInflatePrefix(bytes, size, count, outSize);
}

static unsigned char *deflate(void *data, const void *bytes, size_t size, SXCompressLevel level, size_t *outSize)
{
	(void)data;
	return WMDeflate(bytes, size, compressLevel(level), outSize);
}

static uint32_t crc32(void *data, uint32_t crc, const void *bytes, size_t size)
{
	(void)data;
	return WMCrc32(crc, bytes, size);
}

/* the formats wraster tells: their names are already the platform's ("PNG", "JPEG"...), static strings */
static const char *imageFormat(void *data, const unsigned char *bytes, size_t size)
{
	(void)data;
	return RGetImageDataFormat(bytes, size);
}

/* a JPEG turned is encoded again at the quality pictures are saved with (RSaveImage's), its loss unseen */
#define TURNED_JPEG_QUALITY 90
#define DEGREES_PER_QUARTER_TURN 90.0f

/* decoded, turned and encoded again: a JPEG as a JPEG, any other picture as a PNG */
static unsigned char *turnImage(void *data, const unsigned char *bytes, size_t size, int quarterTurns,
				size_t *outSize)
{
	const char *format = RGetImageDataFormat(bytes, size);
	RImage *image = RDecodeImageData(bytes, size), *turned;
	unsigned char *out;

	(void)data;
	if (image == NULL)
		return NULL;
	/* RRotateImage turns anticlockwise for a positive angle */
	turned = RRotateImage(image, -DEGREES_PER_QUARTER_TURN * (float)quarterTurns);
	RReleaseImage(image);
	if (turned == NULL)
		return NULL;
	if (format && strcmp(format, "JPEG") == 0)
		out = RSaveJPEGToMemory(turned, TURNED_JPEG_QUALITY, outSize);
	else
		out = RSavePNGToMemory(turned, outSize);
	RReleaseImage(turned);
	return out;
}

/* pixels encoded as a PNG */
static unsigned char *encodeImage(void *data, const unsigned char *rgba, int width, int height, size_t *outSize)
{
	RImage *image = ImageFromRGBA(rgba, width, height);
	unsigned char *png;

	(void)data;
	if (image == NULL)
		return NULL;
	png = RSavePNGToMemory(image, outSize);
	RReleaseImage(image);
	return png;
}

/* the pictures wraster decodes; an SVG drawn at the size asked for */
static unsigned char *decodeImage(void *data, const unsigned char *bytes, size_t size, int width, int height,
				  double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	const char *format = RGetImageDataFormat(bytes, size);
	RImage *image;
	unsigned char *rgba;
	size_t count;
	int w, h, alpha;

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
	/* the image's own pixels taken, not copied: RGB widened in place, from the last pixel back */
	*outWidth = (int)image->width;
	*outHeight = (int)image->height;
	alpha = image->format == RRGBAFormat;
	count = (size_t)image->width * (size_t)image->height;
	rgba = RReleaseImageTakingData(image);
	if (rgba && !alpha) {
		unsigned char *wider = realloc(rgba, count * 4);

		if (wider == NULL) {
			free(rgba);
			return NULL;
		}
		rgba = wider;
		for (size_t i = count; i-- > 0;) {
			rgba[4 * i + 3] = 255;
			rgba[4 * i + 2] = rgba[3 * i + 2];
			rgba[4 * i + 1] = rgba[3 * i + 1];
			rgba[4 * i] = rgba[3 * i];
		}
	}
	return rgba;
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
		.inflate = inflate,
		.brotliDecode = brotliDecode,
		.inflatePrefix = inflatePrefix,
		.deflate = deflate,
		.crc32 = crc32,
		.imageFormat = imageFormat,
		.turnImage = turnImage,
		.encodeImage = encodeImage,
		.decodeImage = decodeImage,
	};

	if (paletteScreen == NULL)
		paletteScreen = scr;
	return &platform;
}
